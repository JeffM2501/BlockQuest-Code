#include "ClassesTool.h"

#include "bq/core/CommandLine.h"
#include "bq/game/GameContent.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>

namespace bq::editor
{

namespace
{

using edit::ClassJson;
using edit::ClassSection;

std::string str(const ClassJson& o, const char* k) { return o.is_object() && o.contains(k) && o[k].is_string() ? o[k].get<std::string>() : std::string(); }

u64 fieldKey(const std::string& id, std::string_view field) { return std::hash<std::string>{}(id) ^ (std::hash<std::string_view>{}(field) << 1); }

std::string vfsNameOf(const std::filesystem::path& file, const std::filesystem::path& assetsRoot)
{
    if (file.empty()) return {};
    std::error_code ec;
    const std::string rel = std::filesystem::relative(file, assetsRoot, ec).generic_string();
    return ec || rel.empty() || rel.starts_with("..") ? std::string() : "assets:/" + rel;
}

// A map of names to numbers (stats, per_level, flat, percent).
bool numberMap(const ClassJson& v)
{
    return v.is_object() && std::all_of(v.begin(), v.end(), [](const ClassJson& x)
    { return x.is_number(); });
}

} // namespace

ClassesTool::ClassesTool(const GameContent& c, vfs::AssetSystem& assets) : content(&c), m_assets(&assets) { newDocument(); }

void ClassesTool::newDocument()
{
    doc.newFile();
    path.clear();
    m_openedFrom.clear();
    section = ClassSection::Classes;
    selected.clear();
    m_revSeen = ~0ull;
}

std::string ClassesTool::openFile(const std::filesystem::path& file)
{
    std::vector<u8> bytes;
    if (!readFileBytes(file, bytes)) return "can't read " + file.string();
    std::string err;
    if (!doc.load(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), &err)) return err;
    path = file;
    m_openedFrom = vfsNameOf(file, m_assets->paths.assetsRoot);
    section = ClassSection::Classes;
    for (ClassSection s : edit::kClassSections)
        if (doc.has(s))
        {
            section = s;
            break;
        }
    const auto ids = doc.ids(section);
    selected = ids.empty() ? std::string() : ids.front();
    m_revSeen = ~0ull;
    return {};
}

std::string ClassesTool::saveFile(const std::filesystem::path& file)
{
    if (const auto& p = problems(); !p.empty()) return "not saved, the game would refuse it: " + p.front();
    if (auto err = writeFileAtomic(file, doc.save()); !err.empty()) return err;
    doc.markSaved();
    return {};
}

void ClassesTool::applyOptions(const CommandLine& cli)
{
    if (auto v = cli.get("class-entry"))
        for (ClassSection s : edit::kClassSections)
            if (doc.entry(s, *v))
            {
                section = s;
                selected = *v;
            }
}

std::string ClassesTool::selfName() const
{
    const std::string s = vfsNameOf(path, m_assets->paths.assetsRoot);
    return s.empty() ? m_openedFrom : s;
}

const std::vector<std::string>& ClassesTool::problems()
{
    if (m_revSeen != doc.revision())
    {
        m_revSeen = doc.revision();
        m_problems = doc.problems(m_assets->vfs, selfName(), &content->blockRegistry, content->items);
    }
    return m_problems;
}

void ClassesTool::drawList()
{
    if (ImGui::Begin("Class file"))
    {
        for (ClassSection s : edit::kClassSections)
        {
            if (!doc.has(s)) continue;
            if (ImGui::RadioButton(edit::nameOf(s), section == s) && section != s)
            {
                section = s;
                const auto ids = doc.ids(s);
                selected = ids.empty() ? std::string() : ids.front();
            }
            ImGui::SameLine();
        }
        ImGui::NewLine();
        ImGui::InputTextWithHint("##filter", "filter", m_filter, sizeof(m_filter));
        auto shown = [&](const std::string& id)
        { return m_filter[0] == 0 || id.find(m_filter) != std::string::npos; };
        auto row = [&](const std::string& id)
        {
            const ClassJson* e = doc.entry(section, id);
            const std::string label = e && !str(*e, "name").empty() ? str(*e, "name") : id;
            const bool keystone = e && !str(*e, "script").empty();
            if (ImGui::Selectable(std::format("{}{}##{}", label, keystone ? "  (keystone)" : "", id).c_str(), id == selected)) selected = id;
            ImGui::SameLine();
            ImGui::TextDisabled("%s", id.c_str());
        };
        if (section == ClassSection::Talents)
        {
            for (const auto& tree : doc.trees())
                if (ImGui::TreeNodeEx(tree.c_str(), ImGuiTreeNodeFlags_DefaultOpen))
                {
                    for (const auto& b : doc.branches(tree))
                        if (ImGui::TreeNodeEx((b + "##" + tree).c_str(), ImGuiTreeNodeFlags_DefaultOpen))
                        {
                            for (const auto& id : doc.ids(ClassSection::Talents))
                                if (doc.talentPlace(id) == std::pair{tree, b} && shown(id)) row(id);
                            ImGui::TreePop();
                        }
                    ImGui::TreePop();
                }
        }
        else
            for (const auto& id : doc.ids(section))
                if (shown(id)) row(id);

        ImGui::Separator();
        ImGui::InputTextWithHint("##newid", "new id", m_newId, sizeof(m_newId));
        if (section == ClassSection::Talents)
        {
            ImGui::SliderInt("Row", &m_newRow, 1, 5);
            const auto place = doc.talentPlace(selected);
            if (ImGui::Button("Add talent beside the selected one") && !place.first.empty() && doc.addTalent(place.first, place.second, m_newId, m_newRow))
                selected = m_newId;
        }
        else if (ImGui::Button("Add") && doc.add(section, m_newId))
            selected = m_newId;
        ImGui::SameLine();
        if (ImGui::Button("Remove") && !selected.empty() && doc.remove(section, selected)) selected.clear();
    }
    ImGui::End();
}

void ClassesTool::drawEntry()
{
    if (ImGui::Begin("Class entry") && !selected.empty())
    {
        const ClassJson* e = doc.entry(section, selected);
        if (!e)
        {
            selected.clear();
            ImGui::End();
            return;
        }
        const ClassJson entry = *e; // a copy: edits below change the document
        const std::string id = selected;
        if (section == ClassSection::Talents)
        {
            const auto [tree, branch] = doc.talentPlace(id);
            ImGui::TextDisabled("Talent of %s, branch %s", tree.c_str(), branch.c_str());
        }
        for (const auto& [k, v] : entry.items())
        {
            ImGui::PushID(k.c_str());
            if (v.is_string())
            {
                char buf[512];
                std::snprintf(buf, sizeof(buf), "%s", v.get<std::string>().c_str());
                if (ImGui::InputText(k.c_str(), buf, sizeof(buf), k == "id" ? ImGuiInputTextFlags_EnterReturnsTrue : 0))
                {
                    if (k == "id")
                    {
                        if (doc.set(section, id, k, std::string(buf))) selected = buf;
                    }
                    else doc.set(section, id, k, std::string(buf), fieldKey(id, k));
                }
            }
            else if (v.is_boolean())
            {
                bool b = v.get<bool>();
                if (ImGui::Checkbox(k.c_str(), &b)) doc.set(section, id, k, b);
            }
            else if (v.is_number_integer())
            {
                int n = v.get<int>();
                if (ImGui::InputInt(k.c_str(), &n)) doc.set(section, id, k, n, fieldKey(id, k));
            }
            else if (v.is_number())
            {
                double d = v.get<double>();
                if (ImGui::InputDouble(k.c_str(), &d, 0.0, 0.0, "%.4g")) doc.set(section, id, k, d, fieldKey(id, k));
            }
            else if (numberMap(v))
            {
                ImGui::SeparatorText(k.c_str());
                for (const auto& [stat, val] : v.items())
                {
                    double d = val.get<double>();
                    ImGui::PushID(stat.c_str());
                    ImGui::SetNextItemWidth(140.0f);
                    if (ImGui::InputDouble(stat.c_str(), &d, 0.0, 0.0, "%.4g"))
                    {
                        ClassJson next = v;
                        next[stat] = d;
                        doc.set(section, id, k, next, fieldKey(id, k + "." + stat));
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("x"))
                    {
                        ClassJson next = v;
                        next.erase(stat);
                        doc.set(section, id, k, next);
                    }
                    ImGui::PopID();
                }
                if (ImGui::BeginCombo("##addstat", "add a stat"))
                {
                    for (const auto& [stat, _] : content->config.playerStats)
                        if (!v.contains(stat) && ImGui::Selectable(stat.c_str()))
                        {
                            ClassJson next = v;
                            next[stat] = 0.0;
                            doc.set(section, id, k, next);
                        }
                    ImGui::EndCombo();
                }
            }
            else
            {
                // Lists and other maps (abilities, bonuses, xp_to_next) as text: Apply parses it.
                ImGui::SeparatorText(k.c_str());
                if (m_jsonKey != id + "/" + k)
                {
                    ImGui::TextWrapped("%s", v.dump().c_str());
                    if (ImGui::SmallButton("Edit as text"))
                    {
                        m_jsonKey = id + "/" + k;
                        m_jsonText = v.dump(2);
                    }
                }
                else
                {
                    char buf[8192];
                    std::snprintf(buf, sizeof(buf), "%s", m_jsonText.c_str());
                    if (ImGui::InputTextMultiline("##json", buf, sizeof(buf), ImVec2(-1.0f, ImGui::GetTextLineHeight() * 10.0f))) m_jsonText = buf;
                    const ClassJson parsed = ClassJson::parse(m_jsonText, nullptr, false);
                    ImGui::BeginDisabled(parsed.is_discarded());
                    if (ImGui::Button("Apply"))
                    {
                        doc.set(section, id, k, parsed);
                        m_jsonKey.clear();
                    }
                    ImGui::EndDisabled();
                    if (parsed.is_discarded())
                    {
                        ImGui::SameLine();
                        ImGui::TextDisabled("not valid JSON");
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("Cancel")) m_jsonKey.clear();
                }
            }
            ImGui::PopID();
        }
        // A talent's keystone script, even when it has none yet.
        if (section == ClassSection::Talents && !entry.contains("script"))
        {
            ImGui::SeparatorText("Keystone");
            char buf[256] = {};
            if (ImGui::InputTextWithHint("script", "assets:/scripts/talents/....lua", buf, sizeof(buf), ImGuiInputTextFlags_EnterReturnsTrue) && buf[0])
                doc.set(section, id, "script", std::string(buf));
            ImGui::SetItemTooltip("A hook module: modifyStats, onDamageDealt, onDamageTaken, tooltip (docs/CLASSES_AND_ABILITIES.md#keystones)");
        }
        else if (section == ClassSection::Talents && ImGui::SmallButton("Remove the keystone script"))
            doc.set(section, id, "script", ClassJson());
    }
    ImGui::End();
}

void ClassesTool::drawPanels(EditorContext&)
{
    if (!selected.empty() && !doc.entry(section, selected)) selected.clear();
    drawList();
    drawEntry();
    if (ImGui::Begin("Class problems"))
    {
        const auto& p = problems();
        if (p.empty()) ImGui::TextColored(ImVec4(0.5f, 0.9f, 0.5f, 1.0f), "The game loads this file.");
        for (const auto& line : p) ImGui::TextWrapped("%s", line.c_str());
        const auto scripts = doc.scripts();
        if (!scripts.empty()) ImGui::SeparatorText("Scripts");
        for (const auto& [where, s] : scripts)
        {
            const bool there = m_assets->vfs.readText(s).has_value();
            ImGui::TextColored(there ? ImVec4(0.7f, 0.85f, 0.7f, 1.0f) : ImVec4(0.95f, 0.5f, 0.4f, 1.0f), "%s: %s%s", where.c_str(), s.c_str(), there ? "" : " (missing)");
        }
    }
    ImGui::End();
}

} // namespace bq::editor
