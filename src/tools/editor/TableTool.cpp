#include "TableTool.h"

#include "bq/core/CommandLine.h"
#include "bq/vfs/Vfs.h"

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <format>
#include <unordered_map>

namespace bq::editor
{

namespace
{

using edit::TableJson;

std::string lower(std::string s)
{
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

u64 fieldKey(std::string_view scope, std::string_view field)
{
    u64 h = 0x7A81E001ULL;
    for (char c : scope) h = h * 131 + static_cast<u8>(c);
    h = h * 131 + '/';
    for (char c : field) h = h * 131 + static_cast<u8>(c);
    return h;
}

int resizeCallback(ImGuiInputTextCallbackData* d)
{
    if (d->EventFlag == ImGuiInputTextFlags_CallbackResize)
    {
        auto* s = static_cast<std::string*>(d->UserData);
        s->resize(static_cast<size_t>(d->BufTextLen));
        d->Buf = s->data();
    }
    return 0;
}

bool inputString(const char* label, std::string& s, float lines = 0.0f)
{
    if (lines > 0.0f)
        return ImGui::InputTextMultiline(label, s.data(), s.capacity() + 1, ImVec2(-1.0f, ImGui::GetTextLineHeight() * lines),
            ImGuiInputTextFlags_CallbackResize, resizeCallback, &s);
    return ImGui::InputText(label, s.data(), s.capacity() + 1, ImGuiInputTextFlags_CallbackResize, resizeCallback, &s);
}

bool pickId(const char* label, std::string& value, const std::vector<std::string>& options)
{
    static char filter[64] = {};
    bool changed = false;
    if (ImGui::BeginCombo(label, value.empty() ? "(pick one)" : value.c_str(), ImGuiComboFlags_HeightLarge))
    {
        if (ImGui::IsWindowAppearing())
        {
            filter[0] = 0;
            ImGui::SetKeyboardFocusHere();
        }
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputTextWithHint("##filter", "filter", filter, sizeof(filter));
        const std::string f = lower(filter);
        for (const auto& o : options)
        {
            if (!f.empty() && lower(o).find(f) == std::string::npos) continue;
            if (ImGui::Selectable(o.c_str(), o == value))
            {
                value = o;
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    return changed;
}

bool isHexColor(std::string_view s, float rgba[4])
{
    if (s.size() != 7 && s.size() != 9) return false;
    if (s[0] != '#') return false;
    auto hexByte = [&](size_t pos, float& out) -> bool
    {
        auto hexVal = [](char ch) -> int
        {
            if (ch >= '0' && ch <= '9') return ch - '0';
            if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
            if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
            return -1;
        };
        const int hi = hexVal(s[pos]);
        const int lo = hexVal(s[pos + 1]);
        if (hi < 0 || lo < 0) return false;
        out = static_cast<float>((hi << 4) | lo) / 255.0f;
        return true;
    };
    if (!hexByte(1, rgba[0]) || !hexByte(3, rgba[1]) || !hexByte(5, rgba[2])) return false;
    if (s.size() == 9) return hexByte(7, rgba[3]);
    rgba[3] = 1.0f;
    return true;
}

std::string formatHexColor(const float rgba[4], bool withAlpha)
{
    auto byte = [](float f) -> unsigned
    { return static_cast<unsigned>(std::clamp(static_cast<int>(f * 255.0f + 0.5f), 0, 255)); };
    if (withAlpha) return std::format("#{:02X}{:02X}{:02X}{:02X}", byte(rgba[0]), byte(rgba[1]), byte(rgba[2]), byte(rgba[3]));
    return std::format("#{:02X}{:02X}{:02X}", byte(rgba[0]), byte(rgba[1]), byte(rgba[2]));
}

std::vector<std::string> optionsForField(const GameContent* content, const vfs::WorkspacePaths* paths, std::string_view key)
{
    std::vector<std::string> out;
    if (key == "render")
    {
        return {"cube", "post", "cross", "liquid", "model", "none"};
    }
    if (key == "slot")
    {
        return {"none", "weapon", "offhand", "helm", "chest", "legs", "boots", "ring", "amulet"};
    }
    if (key == "model")
    {
        if (paths)
        {
            const auto modelsRoot = paths->assetsRoot / "models";
            for (const auto& f : listFiles(modelsRoot, ".bqmodel"))
            {
                std::string rel = std::filesystem::relative(f, modelsRoot).generic_string();
                constexpr std::string_view kExt = ".bqmodel";
                if (rel.size() > kExt.size() && rel.ends_with(kExt)) rel.resize(rel.size() - kExt.size());
                out.push_back(std::move(rel));
            }
            std::sort(out.begin(), out.end());
        }
        return out;
    }
    if (!content) return out;
    if (key == "creature" || key == "master")
    {
        for (const auto& c : content->combat.creatures()) out.push_back(c.id);
    }
    else if (key == "loot" || key == "table")
    {
        for (const auto& l : content->items.lootTables()) out.push_back(l.id);
    }
    else if (key == "item" || key == "voucher")
    {
        for (const auto& i : content->items.items()) out.push_back(i.id);
        for (const auto& p : content->items.parts()) out.push_back(p.id);
        for (const auto& g : content->items.gearTemplates()) out.push_back(g.id);
    }
    else if (key == "faction" || key == "org")
    {
        for (const auto& f : content->factions.factions()) out.push_back(f.id);
    }
    else if (key == "skill")
    {
        for (const auto& s : content->skills.skills()) out.push_back(s.id);
    }
    else if (key == "ability")
    {
        for (const auto& a : content->combat.abilities()) out.push_back(a.id);
    }
    else if (key == "status")
    {
        for (const auto& s : content->combat.statuses()) out.push_back(s.id);
    }
    else if (key == "block" || key == "wall_block" || key == "chest_block" || key == "portal_block" ||
        key == "barrier_block" || key == "surface" || key == "subsurface" || key == "depleted" ||
        key == "opened" || key == "to" || key == "foundation_block")
    {
        for (const auto& b : content->blocks) out.push_back(b.name);
    }
    else if (key == "boss")
    {
        for (const auto& c : content->combat.creatures())
            if (!c.npc && !c.dummy) out.push_back(c.id);
    }
    std::sort(out.begin(), out.end());
    return out;
}

bool drawJsonValueEditor(const char* label, const std::string& keyName, TableJson& val, const GameContent* content,
    const vfs::WorkspacePaths* paths, const std::string& pathScope, u64& outMergeKey, bool& outChanged)
{
    ImGui::PushID(label);
    bool edited = false;
    const u64 mk = fieldKey(pathScope, keyName);

    if (val.is_boolean())
    {
        bool b = val.get<bool>();
        if (ImGui::Checkbox(label, &b))
        {
            val = b;
            outMergeKey = 0;
            edited = true;
        }
    }
    else if (val.is_number_integer())
    {
        i64 v = val.get<i64>();
        if (ImGui::InputScalar(label, ImGuiDataType_S64, &v))
        {
            val = v;
            outMergeKey = mk;
            edited = true;
        }
    }
    else if (val.is_number_float())
    {
        double v = val.get<double>();
        if (ImGui::InputDouble(label, &v, 0.1, 1.0, "%.3g"))
        {
            val = v;
            outMergeKey = mk;
            edited = true;
        }
    }
    else if (val.is_string())
    {
        std::string s = val.get<std::string>();
        float rgba[4] = {};
        if (isHexColor(s, rgba))
        {
            const bool hasAlpha = (s.size() == 9);
            const ImGuiColorEditFlags flags = hasAlpha ? ImGuiColorEditFlags_AlphaBar : ImGuiColorEditFlags_NoAlpha;
            if (ImGui::ColorEdit4(label, rgba, flags))
            {
                val = formatHexColor(rgba, hasAlpha);
                outMergeKey = mk;
                edited = true;
            }
        }
        else
        {
            const auto opts = optionsForField(content, paths, keyName);
            if (!opts.empty())
            {
                if (pickId(label, s, opts))
                {
                    val = s;
                    outMergeKey = 0;
                    edited = true;
                }
            }
            else
            {
                const bool multi = s.find('\n') != std::string::npos || s.size() > 72;
                if (inputString(label, s, multi ? 3.5f : 0.0f))
                {
                    val = s;
                    outMergeKey = mk;
                    edited = true;
                }
            }
        }
    }
    else if (val.is_array())
    {
        const std::string header = std::format("{} [{}]", label, val.size());
        if (ImGui::TreeNodeEx(header.c_str(), ImGuiTreeNodeFlags_DefaultOpen))
        {
            int removeIdx = -1;
            int moveIdx = -1, moveDelta = 0;
            for (size_t i = 0; i < val.size(); ++i)
            {
                ImGui::PushID(static_cast<int>(i));
                if (ImGui::SmallButton("^") && i > 0)
                {
                    moveIdx = static_cast<int>(i);
                    moveDelta = -1;
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("v") && i + 1 < val.size())
                {
                    moveIdx = static_cast<int>(i);
                    moveDelta = 1;
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("X")) removeIdx = static_cast<int>(i);
                ImGui::SameLine();

                const std::string elemLabel = std::format("[{}]", i);
                std::string elemKey = keyName;
                if (keyName == "abilities") elemKey = "ability";
                else if (keyName == "statuses" || keyName == "self_statuses") elemKey = "status";
                else if (keyName == "enemies") elemKey = "faction";
                else if (keyName == "materials") elemKey = "material";
                edited |= drawJsonValueEditor(elemLabel.c_str(), elemKey, val[i], content, paths, pathScope + "/" + elemLabel, outMergeKey, outChanged);
                ImGui::PopID();
            }
            if (moveIdx >= 0)
            {
                std::swap(val[static_cast<size_t>(moveIdx)], val[static_cast<size_t>(moveIdx + moveDelta)]);
                outMergeKey = 0;
                edited = true;
            }
            else if (removeIdx >= 0)
            {
                val.erase(val.begin() + removeIdx);
                outMergeKey = 0;
                edited = true;
            }
            if (ImGui::SmallButton("+ Add item"))
            {
                if (!val.empty())
                {
                    const auto& back = val.back();
                    if (back.is_object()) val.push_back(back);
                    else if (back.is_number_integer()) val.push_back(0);
                    else if (back.is_number_float()) val.push_back(0.0);
                    else if (back.is_boolean()) val.push_back(false);
                    else val.push_back("");
                }
                else
                {
                    val.push_back("");
                }
                outMergeKey = 0;
                edited = true;
            }
            ImGui::TreePop();
        }
    }
    else if (val.is_object())
    {
        const std::string header = std::format("{} {{{}}}", label, val.size());
        if (ImGui::TreeNodeEx(header.c_str(), ImGuiTreeNodeFlags_DefaultOpen))
        {
            std::string removeKey;
            for (auto it = val.begin(); it != val.end(); ++it)
            {
                ImGui::PushID(it.key().c_str());
                if (it.key() != "id")
                {
                    if (ImGui::SmallButton("X")) removeKey = it.key();
                    ImGui::SameLine();
                }
                edited |= drawJsonValueEditor(it.key().c_str(), it.key(), it.value(), content, paths, pathScope + "/" + it.key(), outMergeKey, outChanged);
                ImGui::PopID();
            }
            if (!removeKey.empty())
            {
                val.erase(removeKey);
                outMergeKey = 0;
                edited = true;
            }
            ImGui::TreePop();
        }
    }
    else if (val.is_null())
    {
        ImGui::TextDisabled("%s: null", label);
    }

    if (edited) outChanged = true;
    ImGui::PopID();
    return edited;
}

std::string summarizeRow(const TableJson& r)
{
    if (!r.is_object()) return r.dump();
    if (r.contains("entries") && r["entries"].is_array())
    {
        std::string s;
        for (size_t i = 0; i < r["entries"].size(); ++i)
        {
            if (i > 0) s += ", ";
            const auto& e = r["entries"][i];
            if (e.is_object())
            {
                if (e.contains("creature")) s += e.value("creature", "");
                else if (e.contains("item")) s += e.value("item", "");
                else s += e.dump();
            }
            if (i >= 3 && r["entries"].size() > 4)
            {
                s += std::format(" (+{} more)", r["entries"].size() - 4);
                break;
            }
        }
        return s;
    }
    if (r.contains("name") && r["name"].is_string()) return r["name"].get<std::string>();
    if (r.contains("category") && r["category"].is_string()) return r["category"].get<std::string>();
    return std::format("{} fields", r.size());
}

} // namespace

TableTool::TableTool(const GameContent& content, const vfs::WorkspacePaths& paths)
    : m_content(&content), m_paths(paths)
{
    newDocument();
}

void TableTool::newDocument()
{
    doc.newFile("spawn_tables");
    path.clear();
    m_arrayKey = "spawn_tables";
    m_selected = 0;
    m_editRoot = false;
    m_revSeen = ~0ull;
    refresh();
}

void TableTool::nameNew(const std::string& id)
{
    std::string shortId = id;
    if (const size_t slash = shortId.find_last_of('/'); slash != std::string::npos)
        shortId = shortId.substr(slash + 1);
    if (!shortId.empty() && doc.rowCount(m_arrayKey) > 0)
        doc.setRowField(m_arrayKey, 0, "id", shortId);
    refresh();
}

std::string TableTool::openFile(const std::filesystem::path& file)
{
    std::vector<u8> bytes;
    if (!readFileBytes(file, bytes)) return "can't read " + file.string();
    std::string err;
    if (!doc.load(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), &err))
        return file.string() + ": " + err;
    path = file;
    m_arrayKey = doc.primaryArrayKey();
    m_selected = 0;
    m_editRoot = m_arrayKey.empty();
    m_revSeen = ~0ull;
    refresh();
    return {};
}

std::string TableTool::saveFile(const std::filesystem::path& file)
{
    if (auto err = writeFileAtomic(file, doc.save()); !err.empty()) return err;
    path = file;
    doc.markSaved();
    return {};
}

void TableTool::applyOptions(const CommandLine& cli)
{
    if (const auto t = cli.get("table"); t && !t->empty())
    {
        const auto keys = doc.arrayKeys();
        if (std::find(keys.begin(), keys.end(), *t) != keys.end())
        {
            m_arrayKey = *t;
            m_selected = 0;
            m_editRoot = false;
        }
    }
    if (const auto r = cli.get("row"); r && !r->empty()) selectRow(*r);
}

bool TableTool::selectRow(const std::string& id)
{
    const int idx = doc.findRowById(m_arrayKey, id);
    if (idx < 0) return false;
    m_selected = idx;
    m_editRoot = false;
    return true;
}

const std::vector<std::string>& TableTool::problems()
{
    refresh();
    return m_problems;
}

void TableTool::refresh()
{
    if (m_revSeen == doc.revision()) return;
    m_revSeen = doc.revision();
    const std::string src = path.empty() ? std::string() : path.generic_string();
    doc.validate(m_content, src, m_problems);
    encounterChecks();
}

const std::vector<std::string>& TableTool::encounters()
{
    refresh();
    return m_encounters;
}

void TableTool::encounterChecks()
{
    m_encounters.clear();
    if (!m_vfs || !m_content) return;
    const auto& root = doc.state();
    const bool dungeons = root.is_object() && root.contains("dungeons") && root["dungeons"].is_array();
    bool creatures = root.is_object() && root.contains("creatures") && root["creatures"].is_array();
    if (!dungeons && !creatures) return;
    std::string self;
    if (!path.empty())
    {
        std::error_code ec;
        const std::string rel = std::filesystem::relative(path, m_paths.assetsRoot, ec).generic_string();
        if (!ec && !rel.empty() && !rel.starts_with("..")) self = "assets:/" + rel;
    }
    const std::string text = doc.save(), name = self.empty() ? std::string("this file") : self;
    std::vector<std::string> errors;
    if (dungeons)
    {
        DungeonDatabase dd;
        auto files = m_vfs->list("assets:/data/dungeons");
        std::sort(files.begin(), files.end());
        for (const auto& f : files)
            if (f.ends_with(".json") && f != self) dd.parse(m_vfs->readText(f).value_or(""), f, errors);
        dd.parse(text, name, errors);
        if (errors.empty()) dd.validate(m_content->stamps, m_content->blockRegistry, errors);
        if (errors.empty())
            if (const std::string why = dungeonContentError(*m_content, dd, m_vfs); !why.empty()) errors.push_back(why);
        std::set<std::string> here;
        for (const auto& row : root["dungeons"])
            if (row.is_object() && row.contains("id") && row["id"].is_string()) here.insert(row["id"].get<std::string>());
        for (const auto& d : dd.dungeons())
        {
            if (!here.contains(d.id)) continue;
            const CreatureDef* boss = m_content->combat.creature(d.boss);
            m_encounters.push_back(std::format("Dungeon {} ({}): level {}, up to {} players, boss {} (level {}), {} reward table(s), {} Heroic", d.name, d.id, d.level,
                d.maxPlayers, boss ? boss->name : d.boss, boss ? boss->level : 0, d.rewards.size(), d.heroicRewards.size()));
        }
    }
    if (creatures)
    {
        CombatDatabase cdb;
        for (const char* dir : {"assets:/data/classes", "assets:/data/abilities", "assets:/data/statuses", "assets:/data/creatures", "assets:/data/spawns"})
            for (const auto& f : m_vfs->list(dir))
                if (f.ends_with(".json") && f != self) cdb.parse(m_vfs->readText(f).value_or(""), f, errors);
        cdb.parse(text, name, errors);
        if (errors.empty()) cdb.validate(&m_content->items, errors);
        if (errors.empty())
        {
            GameContent c = *m_content;
            c.combat = cdb;
            if (const std::string why = rareContentError(c); !why.empty()) errors.push_back(why);
        }
        std::set<std::string> here;
        for (const auto& row : root["creatures"])
            if (row.is_object() && row.contains("id") && row["id"].is_string()) here.insert(row["id"].get<std::string>());
        for (const auto& cr : cdb.creatures())
        {
            if (!here.contains(cr.id)) continue;
            if (cr.rare)
            {
                std::string biomes;
                for (const auto& b : cr.rare->biomes) biomes += (biomes.empty() ? "" : ", ") + b;
                m_encounters.push_back(std::format("Rare {} ({}): level {}, {}{}, respawn {:.0f}-{:.0f} min, unique {} in {} at {:.0f}%", cr.name, cr.id, cr.level, biomes,
                    cr.rare->cave ? " (caves)" : "", cr.rare->respawnMin / 60.0, cr.rare->respawnMax / 60.0, cr.rare->uniqueAffix.empty() ? "none" : cr.rare->uniqueAffix,
                    cr.rare->uniqueSlot, cr.rare->uniqueChance * 100.0));
            }
            if (cr.worldBoss)
                m_encounters.push_back(std::format("World boss {} ({}): level {}, {} at {} places, arena {:.0f} m, rises every {:.1f}-{:.1f} h", cr.name, cr.id, cr.level,
                    cr.worldBoss->biome, cr.worldBoss->places, cr.worldBoss->arena, cr.worldBoss->respawnMin / 3600.0, cr.worldBoss->respawnMax / 3600.0));
        }
    }
    for (auto& e : errors) m_problems.push_back(std::move(e));
}

void TableTool::drawPanels(EditorContext& ctx)
{
    m_content = ctx.content ? ctx.content : m_content;
    refresh();
    drawRowsPanel();
    drawEntryPanel(ctx);
    drawProblemsPanel();
    drawEncountersPanel();
}

void TableTool::drawEncountersPanel()
{
    if (m_encounters.empty()) return; // only for dungeon and creature files with something to show
    if (ImGui::Begin("Encounters###TableEncounters"))
    {
        ImGui::TextWrapped("Checked as the game loads them with every other file: a dungeon's boss, rooms, rewards and entrances; a rare's biomes and unique; "
                           "a world boss's loot (docs/DUNGEONS.md, docs/COMBAT.md). Problems show under Table problems.");
        for (const auto& e : m_encounters) ImGui::BulletText("%s", e.c_str());
    }
    ImGui::End();
}

void TableTool::drawViewport(EditorContext& ctx)
{
    m_content = ctx.content ? ctx.content : m_content;
    drawPreviewPanel(ctx);
}

void TableTool::drawRowsPanel()
{
    if (!ImGui::Begin("Table rows"))
    {
        ImGui::End();
        return;
    }

    const auto keys = doc.arrayKeys();
    const bool hasRootScalars = [&]
    {
        for (auto it = doc.state().begin(); it != doc.state().end(); ++it)
            if (!it.value().is_array()) return true;
        return false;
    }();

    if (!keys.empty() || hasRootScalars)
    {
        const std::string preview = m_editRoot ? "Root settings" : (m_arrayKey.empty() ? "(none)" : std::format("{} ({})", m_arrayKey, doc.rowCount(m_arrayKey)));
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::BeginCombo("##tableKey", preview.c_str()))
        {
            for (const auto& k : keys)
            {
                const std::string lbl = std::format("{} ({})", k, doc.rowCount(k));
                if (ImGui::Selectable(lbl.c_str(), !m_editRoot && m_arrayKey == k))
                {
                    m_arrayKey = k;
                    m_editRoot = false;
                    m_selected = 0;
                }
            }
            if (hasRootScalars && ImGui::Selectable("Root settings", m_editRoot))
                m_editRoot = true;
            ImGui::EndCombo();
        }
    }

    if (!m_editRoot && !m_arrayKey.empty())
    {
        if (ImGui::SmallButton("+ Add"))
        {
            const size_t n = doc.rowCount(m_arrayKey);
            TableJson row;
            if (m_arrayKey == "spawn_tables") row = edit::newSpawnTableJson(std::format("spawn_{}", n + 1));
            else if (n > 0 && doc.row(m_arrayKey, 0)->is_object())
            {
                row = *doc.row(m_arrayKey, 0);
                if (row.contains("id") && row["id"].is_string()) row["id"] = std::format("new_{}", n + 1);
            }
            else row = TableJson::object({{"id", std::format("new_{}", n + 1)}});
            if (doc.addRow(m_arrayKey, row)) m_selected = static_cast<int>(doc.rowCount(m_arrayKey)) - 1;
        }
        ImGui::SameLine();
        const size_t count = doc.rowCount(m_arrayKey);
        const bool validSel = m_selected >= 0 && static_cast<size_t>(m_selected) < count;
        if (ImGui::SmallButton("Dup") && validSel)
        {
            if (doc.duplicateRow(m_arrayKey, static_cast<size_t>(m_selected))) ++m_selected;
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Up") && validSel && m_selected > 0)
        {
            if (doc.moveRow(m_arrayKey, static_cast<size_t>(m_selected), -1)) --m_selected;
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Down") && validSel && static_cast<size_t>(m_selected + 1) < count)
        {
            if (doc.moveRow(m_arrayKey, static_cast<size_t>(m_selected), 1)) ++m_selected;
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Del") && validSel)
        {
            if (doc.removeRow(m_arrayKey, static_cast<size_t>(m_selected)))
                m_selected = std::max(0, std::min(m_selected, static_cast<int>(doc.rowCount(m_arrayKey)) - 1));
        }

        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputTextWithHint("##rowFilter", "filter rows", m_filter, sizeof(m_filter));
        const std::string f = lower(m_filter);

        if (ImGui::BeginChild("RowList"))
        {
            for (size_t i = 0; i < doc.rowCount(m_arrayKey); ++i)
            {
                const std::string lbl = doc.rowLabel(m_arrayKey, i);
                if (!f.empty() && lower(lbl).find(f) == std::string::npos) continue;
                ImGui::PushID(static_cast<int>(i));
                if (ImGui::Selectable(lbl.c_str(), static_cast<int>(i) == m_selected))
                    m_selected = static_cast<int>(i);
                ImGui::PopID();
            }
        }
        ImGui::EndChild();
    }
    else
    {
        ImGui::TextDisabled("Editing root-level fields.");
    }

    ImGui::End();
}

void TableTool::drawSpawnTableEditor(EditorContext& ctx, const TableJson& row)
{
    (void)ctx;
    TableJson edited = row;
    u64 mergeKey = 0;
    bool changed = false;

    std::string id = edited.value("id", std::string());
    if (inputString("ID", id))
    {
        edited["id"] = id;
        mergeKey = fieldKey("spawn", "id");
        changed = true;
    }

    // Count: int or [min, max]
    int cMin = 1, cMax = 1;
    bool isRange = false;
    if (edited.contains("count"))
    {
        const auto& c = edited["count"];
        if (c.is_array() && c.size() == 2 && c[0].is_number_integer() && c[1].is_number_integer())
        {
            isRange = true;
            cMin = c[0].get<int>();
            cMax = c[1].get<int>();
        }
        else if (c.is_number_integer())
        {
            cMin = cMax = c.get<int>();
        }
    }
    if (ImGui::Checkbox("Count range", &isRange))
    {
        if (isRange) edited["count"] = TableJson::array({std::clamp(cMin, 1, 12), std::clamp(std::max(cMin, cMax), 1, 12)});
        else edited["count"] = std::clamp(cMin, 1, 12);
        changed = true;
    }
    if (isRange)
    {
        int range[2] = {cMin, cMax};
        if (ImGui::DragInt2("Count [min, max]", range, 0.1f, 1, 12))
        {
            range[0] = std::clamp(range[0], 1, 12);
            range[1] = std::clamp(std::max(range[0], range[1]), 1, 12);
            edited["count"] = TableJson::array({range[0], range[1]});
            mergeKey = fieldKey("spawn", "count");
            changed = true;
        }
    }
    else
    {
        if (ImGui::SliderInt("Count", &cMin, 1, 12))
        {
            edited["count"] = cMin;
            mergeKey = fieldKey("spawn", "count");
            changed = true;
        }
    }

    float spread = static_cast<float>(edited.value("spread", 2.0));
    if (ImGui::DragFloat("Spread (m)", &spread, 0.1f, 0.0f, 20.0f, "%.2f"))
    {
        edited["spread"] = static_cast<double>(std::max(0.0f, spread));
        mergeKey = fieldKey("spawn", "spread");
        changed = true;
    }

    bool hasRespawn = edited.contains("respawn_seconds") && edited["respawn_seconds"].is_number();
    if (ImGui::Checkbox("Respawn override", &hasRespawn))
    {
        if (hasRespawn) edited["respawn_seconds"] = 120.0;
        else edited.erase("respawn_seconds");
        changed = true;
    }
    if (hasRespawn)
    {
        float resp = static_cast<float>(edited.value("respawn_seconds", 120.0));
        if (ImGui::DragFloat("Respawn (s)", &resp, 1.0f, 0.0f, 3600.0f, "%.1f"))
        {
            edited["respawn_seconds"] = static_cast<double>(std::max(0.0f, resp));
            mergeKey = fieldKey("spawn", "respawn_seconds");
            changed = true;
        }
    }

    ImGui::SeparatorText("Creatures");
    if (!edited.contains("entries") || !edited["entries"].is_array())
        edited["entries"] = TableJson::array();

    auto& entries = edited["entries"];
    double totalWeight = 0.0;
    for (const auto& e : entries)
        if (e.is_object()) totalWeight += std::max(0.0, e.value("weight", 1.0));

    const auto creatureIds = optionsForField(m_content, &m_paths, "creature");
    int removeIdx = -1, moveIdx = -1, moveDelta = 0;

    for (size_t i = 0; i < entries.size(); ++i)
    {
        auto& e = entries[i];
        if (!e.is_object()) continue;
        ImGui::PushID(static_cast<int>(i));

        std::string cid = e.value("creature", std::string());
        ImGui::SetNextItemWidth(160.0f);
        if (pickId("##creature", cid, creatureIds))
        {
            e["creature"] = cid;
            changed = true;
        }
        ImGui::SameLine();

        double w = e.value("weight", 1.0);
        ImGui::SetNextItemWidth(70.0f);
        if (ImGui::InputDouble("##weight", &w, 0.0, 0.0, "%.2g"))
        {
            e["weight"] = std::max(0.01, w);
            mergeKey = fieldKey("spawn", std::format("w{}", i));
            changed = true;
        }
        ImGui::SameLine();
        const double pct = totalWeight > 0.0 ? (std::max(0.0, w) / totalWeight) * 100.0 : 0.0;
        ImGui::TextDisabled("%.0f%%", pct);

        ImGui::SameLine();
        if (ImGui::SmallButton("^") && i > 0)
        {
            moveIdx = static_cast<int>(i);
            moveDelta = -1;
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("v") && i + 1 < entries.size())
        {
            moveIdx = static_cast<int>(i);
            moveDelta = 1;
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("X") && entries.size() > 1) removeIdx = static_cast<int>(i);

        ImGui::PopID();
    }
    if (moveIdx >= 0)
    {
        std::swap(entries[static_cast<size_t>(moveIdx)], entries[static_cast<size_t>(moveIdx + moveDelta)]);
        mergeKey = 0;
        changed = true;
    }
    else if (removeIdx >= 0)
    {
        entries.erase(entries.begin() + removeIdx);
        mergeKey = 0;
        changed = true;
    }

    if (ImGui::Button("+ Add creature"))
    {
        const std::string fallback = creatureIds.empty() ? "wolf" : creatureIds.front();
        entries.push_back(TableJson{{"creature", fallback}, {"weight", 1}});
        mergeKey = 0;
        changed = true;
    }

    // Show any extra unknown fields on this spawn table
    bool hasExtra = false;
    for (auto it = edited.begin(); it != edited.end(); ++it)
    {
        const auto& k = it.key();
        if (k != "id" && k != "count" && k != "spread" && k != "respawn_seconds" && k != "entries")
        {
            hasExtra = true;
            break;
        }
    }
    if (hasExtra && ImGui::CollapsingHeader("Extra fields"))
    {
        for (auto it = edited.begin(); it != edited.end(); ++it)
        {
            const auto& k = it.key();
            if (k == "id" || k == "count" || k == "spread" || k == "respawn_seconds" || k == "entries") continue;
            drawJsonValueEditor(k.c_str(), k, it.value(), m_content, &m_paths, id + "/extra", mergeKey, changed);
        }
    }

    if (changed) doc.setRow(m_arrayKey, static_cast<size_t>(m_selected), edited, "Edit spawn table", mergeKey);
}

void TableTool::drawEntryPanel(EditorContext& ctx)
{
    if (!ImGui::Begin("Table entry"))
    {
        ImGui::End();
        return;
    }
    (void)ctx;

    if (m_editRoot || m_arrayKey.empty())
    {
        TableJson root = doc.state();
        u64 mergeKey = 0;
        bool changed = false;
        std::string removeKey;
        for (auto it = root.begin(); it != root.end(); ++it)
        {
            if (it.value().is_array()) continue;
            ImGui::PushID(it.key().c_str());
            if (ImGui::SmallButton("X")) removeKey = it.key();
            ImGui::SameLine();
            drawJsonValueEditor(it.key().c_str(), it.key(), it.value(), m_content, &m_paths, "root", mergeKey, changed);
            ImGui::PopID();
        }
        if (!removeKey.empty()) doc.removeRootField(removeKey);
        else if (changed)
        {
            for (auto it = root.begin(); it != root.end(); ++it)
                if (!it.value().is_array() && (!doc.state().contains(it.key()) || doc.state()[it.key()] != it.value()))
                    doc.setRootField(it.key(), it.value(), mergeKey);
        }
    }
    else if (m_selected >= 0 && static_cast<size_t>(m_selected) < doc.rowCount(m_arrayKey))
    {
        const TableJson* row = doc.row(m_arrayKey, static_cast<size_t>(m_selected));
        if (row && row->is_object())
        {
            if (m_arrayKey == "spawn_tables")
            {
                drawSpawnTableEditor(ctx, *row);
            }
            else
            {
                TableJson edited = *row;
                u64 mergeKey = 0;
                bool changed = false;
                std::string removeKey;
                const std::string scope = std::format("{}/{}", m_arrayKey, m_selected);

                const std::string prevRender = (m_arrayKey == "blocks" && edited.contains("render") && edited["render"].is_string()) ? edited["render"].get<std::string>() : std::string();

                for (auto it = edited.begin(); it != edited.end(); ++it)
                {
                    ImGui::PushID(it.key().c_str());
                    if (it.key() != "id")
                    {
                        if (ImGui::SmallButton("X")) removeKey = it.key();
                        ImGui::SameLine();
                    }
                    drawJsonValueEditor(it.key().c_str(), it.key(), it.value(), m_content, &m_paths, scope, mergeKey, changed);
                    ImGui::PopID();
                }
                if (m_arrayKey == "blocks" && edited.contains("render") && edited["render"].is_string())
                {
                    const std::string curRender = edited["render"].get<std::string>();
                    if (curRender != prevRender)
                    {
                        if (curRender == "model")
                        {
                            if (!edited.contains("model")) edited["model"] = "";
                            edited.erase("post_size");
                        }
                        else
                        {
                            edited.erase("model");
                            edited.erase("connect");
                            if (curRender != "liquid") edited.erase("flow_range");
                            if (curRender == "post" && !edited.contains("post_size")) edited["post_size"] = TableJson::array({0.2, 0.7});
                            if (curRender == "liquid") edited["solid"] = false;
                        }
                    }
                }
                if (!removeKey.empty())
                {
                    edited.erase(removeKey);
                    mergeKey = 0;
                    changed = true;
                }

                if (m_arrayKey == "blocks")
                {
                    ImGui::Separator();
                    if (ImGui::BeginCombo("##addBlockField", "Add block field..."))
                    {
                        auto offerField = [&](const char* name, const char* desc, auto makeDefault)
                        {
                            if (edited.contains(name)) return;
                            if (ImGui::Selectable(std::format("{}  ({})", name, desc).c_str()))
                            {
                                edited[name] = makeDefault();
                                mergeKey = 0;
                                changed = true;
                            }
                        };
                        offerField("render", "cube / post / cross / liquid / model / none", []
                        { return TableJson("cube"); });
                        offerField("model", "path under assets/models (for render=model)", []
                        { return TableJson(""); });
                        offerField("connect", "auto-connecting model (for render=model)", []
                        { return TableJson{{"model", ""}, {"group", ""}, {"solid", true}}; });
                        offerField("post_size", "[width, height] (for render=post)", []
                        { return TableJson::array({0.2, 0.7}); });
                        offerField("textures", "face textures { all / top / side / bottom }", []
                        { return TableJson{{"all", ""}}; });
                        offerField("debug_color", "hex color #RRGGBB", []
                        { return TableJson("#808080"); });
                        offerField("solid", "blocks movement (bool)", []
                        { return TableJson(true); });
                        offerField("allow_partial", "allow partial height shapes (bool)", []
                        { return TableJson(true); });
                        offerField("allow_ramp", "allow ramp shapes (bool)", []
                        { return TableJson(true); });
                        offerField("tint_noise", "per-cell color variation 0..0.5", []
                        { return TableJson(0.0); });
                        offerField("replaceable", "grass/plants replaced when building (bool)", []
                        { return TableJson(false); });
                        offerField("climbable", "ladder/vine surface (bool)", []
                        { return TableJson(false); });
                        offerField("flow_range", "liquid horizontal spread 0..3 (for render=liquid)", []
                        { return TableJson(3); });
                        offerField("contact_damage", "damage per second when touched", []
                        { return TableJson(20.0); });
                        offerField("light", "emitted point light", []
                        { return TableJson{{"color", TableJson::array({1.0, 0.85, 0.6})}, {"radius", 6.0}, {"intensity", 1.0}, {"flicker", 0.0}}; });
                        offerField("particles", "particle effect", []
                        { return TableJson{{"effect", ""}, {"offset", TableJson::array({0.0, 0.5, 0.0})}}; });
                        offerField("gather", "resource node settings",
                            []
                        {
                            return TableJson{{"skill", ""}, {"xp", 5}, {"min_level", 1}, {"seconds", 1.5}, {"tool", ""}, {"tool_required", false},
                                {"depleted", "air"}, {"regrow_seconds", 120.0},
                                {"drops", TableJson::array({TableJson{{"item", ""}, {"min", 1}, {"max", 1}, {"chance", 1.0}}})}};
                        });
                        offerField("loot", "chest loot table & opened block", []
                        { return TableJson{{"table", ""}, {"opened", ""}, {"refill_seconds", 600.0}}; });
                        offerField("toggle", "switch to another block on use", []
                        { return TableJson{{"to", ""}, {"revert_seconds", 0.0}, {"hint", ""}}; });
                        ImGui::EndCombo();
                    }
                }

                ImGui::Separator();
                ImGui::SetNextItemWidth(130.0f);
                ImGui::InputTextWithHint("##newField", "new field", m_newFieldName, sizeof(m_newFieldName));
                ImGui::SameLine();
                static constexpr const char* kTypes[] = {"string", "int", "float", "bool", "array", "object"};
                ImGui::SetNextItemWidth(80.0f);
                ImGui::Combo("##newType", &m_newFieldType, kTypes, static_cast<int>(std::size(kTypes)));
                ImGui::SameLine();
                if (ImGui::Button("+ Field") && m_newFieldName[0] != '\0' && !edited.contains(m_newFieldName))
                {
                    TableJson init;
                    switch (m_newFieldType)
                    {
                        case 0: init = ""; break;
                        case 1: init = 0; break;
                        case 2: init = 0.0; break;
                        case 3: init = false; break;
                        case 4: init = TableJson::array(); break;
                        case 5: init = TableJson::object(); break;
                        default: init = ""; break;
                    }
                    edited[m_newFieldName] = std::move(init);
                    m_newFieldName[0] = '\0';
                    mergeKey = 0;
                    changed = true;
                }

                if (changed) doc.setRow(m_arrayKey, static_cast<size_t>(m_selected), edited, "Edit " + m_arrayKey, mergeKey);
            }
        }
        else if (row)
        {
            TableJson edited = *row;
            u64 mergeKey = 0;
            bool changed = false;
            drawJsonValueEditor("Value", m_arrayKey, edited, m_content, &m_paths, m_arrayKey, mergeKey, changed);
            if (changed) doc.setRow(m_arrayKey, static_cast<size_t>(m_selected), edited, "Edit " + m_arrayKey, mergeKey);
        }
    }
    else
    {
        ImGui::TextDisabled("Select a row to edit.");
    }

    ImGui::End();
}

void TableTool::drawProblemsPanel()
{
    if (!ImGui::Begin("Table problems###TableProblems"))
    {
        ImGui::End();
        return;
    }
    if (m_problems.empty())
    {
        ImGui::TextColored(ImVec4(0.4f, 0.9f, 0.4f, 1.0f), "No problems.");
    }
    else
    {
        for (const auto& p : m_problems)
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "%s", p.c_str());
    }
    ImGui::End();
}

void TableTool::drawPreviewPanel(EditorContext& ctx)
{
    if (!ImGui::Begin("Table preview"))
    {
        ImGui::End();
        return;
    }
    (void)ctx;

    if (!path.empty()) ImGui::TextDisabled("File: %s", path.generic_string().c_str());
    else ImGui::TextDisabled("Untitled table");

    if (!m_arrayKey.empty() && doc.rowCount(m_arrayKey) > 0)
    {
        const ImGuiTableFlags tflags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY;
        const float tableH = std::max(180.0f, ImGui::GetContentRegionAvail().y * 0.65f);
        if (m_arrayKey == "spawn_tables")
        {
            if (ImGui::BeginTable("SpawnsTable", 6, tflags, ImVec2(0.0f, tableH)))
            {
                ImGui::TableSetupColumn("ID");
                ImGui::TableSetupColumn("Count", ImGuiTableColumnFlags_WidthFixed, 64.0f);
                ImGui::TableSetupColumn("Spread", ImGuiTableColumnFlags_WidthFixed, 64.0f);
                ImGui::TableSetupColumn("Respawn", ImGuiTableColumnFlags_WidthFixed, 72.0f);
                ImGui::TableSetupColumn("Creatures");
                ImGui::TableSetupColumn("Stamps");
                ImGui::TableHeadersRow();

                // Build stamp usage map once per frame (small list)
                std::unordered_map<std::string, std::string> usedBy;
                if (m_content)
                {
                    for (const auto& s : m_content->stamps.stamps())
                        for (const auto& m : s.meta.markers)
                            if (m.type == StampMarkerType::MobSpawn && !m.tag.empty())
                            {
                                auto& u = usedBy[m.tag];
                                if (!u.empty()) u += ", ";
                                u += s.meta.id;
                            }
                }

                for (size_t i = 0; i < doc.rowCount(m_arrayKey); ++i)
                {
                    const auto* r = doc.row(m_arrayKey, i);
                    if (!r || !r->is_object()) continue;
                    const std::string id = r->value("id", std::string());
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::PushID(static_cast<int>(i));
                    if (ImGui::Selectable(id.empty() ? "(no id)" : id.c_str(), static_cast<int>(i) == m_selected && !m_editRoot,
                            ImGuiSelectableFlags_SpanAllColumns))
                    {
                        m_selected = static_cast<int>(i);
                        m_editRoot = false;
                    }
                    ImGui::PopID();

                    ImGui::TableNextColumn();
                    if (r->contains("count"))
                    {
                        const auto& c = (*r)["count"];
                        if (c.is_array() && c.size() == 2) ImGui::Text("%d..%d", c[0].get<int>(), c[1].get<int>());
                        else if (c.is_number_integer()) ImGui::Text("%d", c.get<int>());
                    }
                    else ImGui::TextDisabled("1");

                    ImGui::TableNextColumn();
                    ImGui::Text("%.1fm", r->value("spread", 2.0));

                    ImGui::TableNextColumn();
                    if (r->contains("respawn_seconds") && (*r)["respawn_seconds"].is_number())
                        ImGui::Text("%.0fs", (*r)["respawn_seconds"].get<double>());
                    else ImGui::TextDisabled("-");

                    ImGui::TableNextColumn();
                    std::string creaturesText;
                    if (r->contains("entries") && (*r)["entries"].is_array())
                    {
                        double sum = 0.0;
                        for (const auto& e : (*r)["entries"])
                            if (e.is_object()) sum += std::max(0.0, e.value("weight", 1.0));
                        for (size_t j = 0; j < (*r)["entries"].size(); ++j)
                        {
                            const auto& e = (*r)["entries"][j];
                            if (!e.is_object()) continue;
                            if (!creaturesText.empty()) creaturesText += ", ";
                            const double w = std::max(0.0, e.value("weight", 1.0));
                            const double pct = sum > 0.0 ? (w / sum) * 100.0 : 0.0;
                            creaturesText += std::format("{} ({:.0f}%)", e.value("creature", std::string()), pct);
                        }
                    }
                    ImGui::TextUnformatted(creaturesText.c_str());

                    ImGui::TableNextColumn();
                    if (auto it = usedBy.find(id); it != usedBy.end()) ImGui::TextUnformatted(it->second.c_str());
                    else ImGui::TextDisabled("-");
                }
                ImGui::EndTable();
            }
        }
        else
        {
            if (ImGui::BeginTable("GenericTable", 3, tflags, ImVec2(0.0f, tableH)))
            {
                ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 36.0f);
                ImGui::TableSetupColumn("ID / Name", ImGuiTableColumnFlags_WidthFixed, 220.0f);
                ImGui::TableSetupColumn("Summary");
                ImGui::TableHeadersRow();

                for (size_t i = 0; i < doc.rowCount(m_arrayKey); ++i)
                {
                    const auto* r = doc.row(m_arrayKey, i);
                    if (!r) continue;
                    const std::string lbl = doc.rowLabel(m_arrayKey, i);
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::Text("%zu", i);
                    ImGui::TableNextColumn();
                    ImGui::PushID(static_cast<int>(i));
                    if (ImGui::Selectable(lbl.c_str(), static_cast<int>(i) == m_selected && !m_editRoot,
                            ImGuiSelectableFlags_SpanAllColumns))
                    {
                        m_selected = static_cast<int>(i);
                        m_editRoot = false;
                    }
                    ImGui::PopID();
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(summarizeRow(*r).c_str());
                }
                ImGui::EndTable();
            }
        }
    }

    if (ImGui::CollapsingHeader("JSON preview"))
    {
        std::string text = doc.save();
        ImGui::InputTextMultiline("##jsonPreview", text.data(), text.size() + 1, ImVec2(-1.0f, -1.0f), ImGuiInputTextFlags_ReadOnly);
    }

    ImGui::End();
}

} // namespace bq::editor
