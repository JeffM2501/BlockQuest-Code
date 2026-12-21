#include "AchievementTool.h"

#include "bq/core/CommandLine.h"
#include "bq/quest/Achievements.h"

#include <imgui.h>

#include <algorithm>
#include <cstring>
#include <format>

namespace bq::editor
{

namespace
{

constexpr const char* kKinds[] = {"kill", "dungeon", "world_boss", "quest", "fish", "gather", "craft", "script", "level", "skill", "towns", "explore"};

std::string str(const edit::AchJson& o, const char* k) { return o.is_object() && o.contains(k) && o[k].is_string() ? o[k].get<std::string>() : std::string(); }

int num(const edit::AchJson& o, const char* k, int fallback) { return o.is_object() && o.contains(k) && o[k].is_number() ? o[k].get<int>() : fallback; }

std::vector<std::string> ofList(const edit::AchJson& o)
{
    std::vector<std::string> out;
    if (!o.is_object() || !o.contains("of")) return out;
    if (o["of"].is_string()) out.push_back(o["of"].get<std::string>());
    else if (o["of"].is_array())
        for (const auto& e : o["of"])
            if (e.is_string()) out.push_back(e.get<std::string>());
    return out;
}

// One entry stays a string, as the shipped file writes it.
edit::AchJson ofJson(const std::vector<std::string>& of)
{
    if (of.empty()) return {};
    if (of.size() == 1) return of.front();
    return edit::AchJson(of);
}

std::string vfsNameOf(const std::filesystem::path& file, const std::filesystem::path& assetsRoot)
{
    if (file.empty()) return {};
    std::error_code ec;
    const std::string rel = std::filesystem::relative(file, assetsRoot, ec).generic_string();
    return ec || rel.empty() || rel.starts_with("..") ? std::string() : "assets:/" + rel;
}

// Text fields edit through a buffer; the same field in a row is one undo step.
bool inputText(const char* label, const std::string& value, std::string& out)
{
    char buf[256];
    std::snprintf(buf, sizeof(buf), "%s", value.c_str());
    if (!ImGui::InputText(label, buf, sizeof(buf))) return false;
    out = buf;
    return true;
}

} // namespace

AchievementTool::AchievementTool(const GameContent& c, vfs::AssetSystem& assets) : content(&c), m_assets(&assets) { newDocument(); }

void AchievementTool::newDocument()
{
    doc.newFile();
    path.clear();
    m_openedFrom.clear();
    selected.clear();
    category.clear();
    m_revSeen = ~0ull;
}

std::string AchievementTool::openFile(const std::filesystem::path& file)
{
    std::vector<u8> bytes;
    if (!readFileBytes(file, bytes)) return "can't read " + file.string();
    std::string err;
    if (!doc.load(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), &err)) return err;
    path = file;
    m_openedFrom = vfsNameOf(file, m_assets->paths.assetsRoot);
    const auto cats = doc.categories();
    category = cats.empty() ? std::string() : cats.front();
    selected.clear();
    for (const auto& id : doc.ids())
        if (const auto* e = doc.entry(id); e && str(*e, "category") == category)
        {
            selected = id;
            break;
        }
    m_revSeen = ~0ull;
    return {};
}

std::string AchievementTool::saveFile(const std::filesystem::path& file)
{
    if (const auto& p = problems(); !p.empty()) return "not saved, the game would refuse it: " + p.front();
    if (auto err = writeFileAtomic(file, doc.save()); !err.empty()) return err;
    doc.markSaved();
    return {};
}

void AchievementTool::applyOptions(const CommandLine& cli)
{
    if (auto a = cli.get("achievement"))
        if (const auto* e = doc.entry(*a))
        {
            selected = *a;
            category = str(*e, "category");
        }
}

std::string AchievementTool::selfName() const
{
    const std::string s = vfsNameOf(path, m_assets->paths.assetsRoot);
    return s.empty() ? m_openedFrom : s;
}

const std::vector<std::string>& AchievementTool::problems()
{
    if (m_revSeen != doc.revision())
    {
        m_revSeen = doc.revision();
        m_problems = doc.problems(m_assets->vfs, selfName(), *content);
    }
    return m_problems;
}

void AchievementTool::drawPanels(EditorContext& ctx)
{
    if (!selected.empty() && !doc.entry(selected)) selected.clear();
    if (!category.empty() && !doc.category(category)) category.clear();

    if (ImGui::Begin("Achievement categories"))
    {
        for (const auto& id : doc.categories())
        {
            const auto* c = doc.category(id);
            size_t n = 0, points = 0;
            for (const auto& a : doc.ids())
                if (const auto* e = doc.entry(a); e && str(*e, "category") == id) ++n, points += static_cast<size_t>(num(*e, "points", 10));
            if (ImGui::Selectable(std::format("{} ({}, {} points)##c{}", str(*c, "name"), n, points, id).c_str(), id == category)) category = id;
        }
        ImGui::Separator();
        ImGui::SetNextItemWidth(140.0f);
        ImGui::InputTextWithHint("##newcat", "new category id", m_newCategory, sizeof(m_newCategory));
        ImGui::SameLine();
        if (ImGui::Button("+ Category"))
        {
            if (doc.addCategory(m_newCategory, m_newCategory)) category = m_newCategory, m_newCategory[0] = 0;
            else ctx.status("A category needs a new id");
        }
        if (!category.empty())
        {
            std::string name;
            if (inputText("Name##catname", str(*doc.category(category), "name"), name)) doc.setCategoryName(category, name, std::hash<std::string>{}(category) ^ 7);
            if (ImGui::Button("Remove category") && !doc.removeCategory(category)) ctx.status("Only an empty category can be removed");
        }
    }
    ImGui::End();

    if (ImGui::Begin("Achievement list"))
    {
        if (ImGui::BeginTable("##ach", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollY, ImVec2(0.0f, -ImGui::GetFrameHeightWithSpacing() * 1.5f)))
        {
            ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch, 3.0f);
            ImGui::TableSetupColumn("Counts", ImGuiTableColumnFlags_WidthStretch, 3.0f);
            ImGui::TableSetupColumn("n", ImGuiTableColumnFlags_WidthStretch, 1.0f);
            ImGui::TableSetupColumn("Points", ImGuiTableColumnFlags_WidthStretch, 1.0f);
            ImGui::TableSetupColumn("Title", ImGuiTableColumnFlags_WidthStretch, 2.0f);
            ImGui::TableHeadersRow();
            for (const auto& id : doc.ids())
            {
                const auto& e = *doc.entry(id);
                if (str(e, "category") != category) continue;
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                if (ImGui::Selectable(std::format("{}##a{}", str(e, "name"), id).c_str(), id == selected, ImGuiSelectableFlags_SpanAllColumns)) selected = id;
                ImGui::TableNextColumn();
                std::string of;
                for (const auto& o : ofList(e)) of += (of.empty() ? " " : " + ") + o;
                ImGui::Text("%s%s", str(e, "kind").c_str(), of.c_str());
                ImGui::TableNextColumn();
                ImGui::Text("%d", num(e, "n", 1));
                ImGui::TableNextColumn();
                ImGui::Text("%d", num(e, "points", 10));
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(str(e, "title").c_str());
            }
            ImGui::EndTable();
        }
        ImGui::SetNextItemWidth(140.0f);
        ImGui::InputTextWithHint("##newid", "new id", m_newId, sizeof(m_newId));
        ImGui::SameLine();
        if (ImGui::Button("+ Add"))
        {
            if (category.empty()) ctx.status("Pick or add a category first");
            else if (doc.add(m_newId, category)) selected = m_newId, m_newId[0] = 0;
            else ctx.status("An achievement needs a new id");
        }
        ImGui::SameLine();
        if (ImGui::Button("Duplicate") && !selected.empty())
        {
            if (doc.duplicate(selected, m_newId)) selected = m_newId, m_newId[0] = 0;
            else ctx.status("Type a new id for the copy");
        }
        ImGui::SameLine();
        if (ImGui::Button("Remove") && !selected.empty())
        {
            ctx.status("Removed " + selected + " (Ctrl+Z to undo)");
            doc.remove(selected);
        }
        ImGui::SameLine();
        if (ImGui::ArrowButton("##up", ImGuiDir_Up) && !selected.empty()) doc.move(selected, -1);
        ImGui::SameLine();
        if (ImGui::ArrowButton("##down", ImGuiDir_Down) && !selected.empty()) doc.move(selected, 1);
    }
    ImGui::End();

    if (ImGui::Begin("Achievement") && !selected.empty())
    {
        const auto& e = *doc.entry(selected);
        const u64 k = std::hash<std::string>{}(selected);
        ImGui::Text("%s", selected.c_str());
        std::string text;
        if (inputText("Name", str(e, "name"), text)) doc.set(selected, "name", text, k ^ 1);
        if (inputText("Text", str(e, "text"), text)) doc.set(selected, "text", text, k ^ 2);
        if (ImGui::BeginCombo("Category", str(e, "category").c_str()))
        {
            for (const auto& c : doc.categories())
                if (ImGui::Selectable(c.c_str(), c == str(e, "category")))
                {
                    doc.set(selected, "category", c);
                    category = c;
                }
            ImGui::EndCombo();
        }
        int points = num(e, "points", 10), n = num(e, "n", 1);
        if (ImGui::SliderInt("Points", &points, 0, 100)) doc.set(selected, "points", points, k ^ 3);
        const std::string kind = str(e, "kind");
        if (ImGui::BeginCombo("Kind", kind.c_str()))
        {
            for (const char* kk : kKinds)
                if (ImGui::Selectable(kk, kind == kk) && kind != kk)
                {
                    doc.set(selected, "kind", std::string(kk));
                    doc.set(selected, "of", {}); // what one kind counts means nothing to another
                }
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("kill, dungeon, world_boss, quest, fish, gather, craft: counted when the server reports one\n"
                              "script: only bq.achievement.add counts it\nlevel, skill, towns, explore: reached when the character's value is n");
        if (ImGui::InputInt(AchievementDatabase::statKind(kind) ? "Value to reach" : "Count", &n)) doc.set(selected, "n", std::clamp(n, 1, 1000000), k ^ 4);
        // `of`: every entry must match (an id, or a tag such as rare or heroic).
        if (kind != "level" && kind != "towns" && kind != "explore" && kind != "script")
        {
            auto of = ofList(e);
            ImGui::SeparatorText(kind == "skill" ? "Skill" : "Counts only (all of)");
            for (size_t i = 0; i < of.size(); ++i)
            {
                ImGui::BulletText("%s", of[i].c_str());
                ImGui::SameLine();
                if (ImGui::SmallButton(std::format("x##of{}", i).c_str()))
                {
                    auto next = of;
                    next.erase(next.begin() + static_cast<std::ptrdiff_t>(i));
                    doc.set(selected, "of", ofJson(next));
                    break;
                }
            }
            if (of.empty()) ImGui::TextDisabled(kind == "skill" ? "Pick the skill" : "Anything of this kind");
            if (ImGui::BeginCombo("##addof", "+ add", ImGuiComboFlags_HeightLarge))
            {
                for (const auto& o : edit::achievementOfOptions(*content, kind))
                    if (std::find(of.begin(), of.end(), o) == of.end() && ImGui::Selectable(o.c_str()))
                    {
                        auto next = kind == "skill" ? std::vector<std::string>{} : of;
                        next.push_back(o);
                        doc.set(selected, "of", ofJson(next));
                    }
                ImGui::EndCombo();
            }
        }
        ImGui::SeparatorText("Title");
        if (inputText("Title", str(e, "title"), text)) doc.set(selected, "title", text.empty() ? edit::AchJson() : edit::AchJson(text), k ^ 5);
        ImGui::SetItemTooltip("Worn under the name once earned; at most 24 characters, one achievement each");
    }
    ImGui::End();

    if (ImGui::Begin("Achievement problems"))
    {
        if (problems().empty()) ImGui::TextColored(ImVec4(0.5f, 0.9f, 0.5f, 1.0f), "The game loads this file.");
        for (const auto& p : problems()) ImGui::TextWrapped("%s", p.c_str());
    }
    ImGui::End();
}

} // namespace bq::editor
