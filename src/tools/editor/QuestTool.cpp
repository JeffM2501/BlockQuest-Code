#include "QuestTool.h"

#include "bq/combat/Factions.h"
#include "bq/core/CommandLine.h"

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <format>

namespace bq::editor
{

namespace
{

using edit::QuestJson;

constexpr const char* kSourceKinds[] = {"npc", "creature", "block", "item", "org"}; // as QuestSourceKind
constexpr const char* kObjectiveKinds[] = {"kill", "gather", "craft", "collect", "talk", "use", "visit", "script"};
constexpr int kObjectiveKindCount = static_cast<int>(std::size(kObjectiveKinds));
constexpr const char* kObjectiveHelp[] = {
    "kill: a mob dies and you share the kill (as for XP)",
    "gather: you gather the item, each one counts",
    "craft: you refine, make or assemble it",
    "collect: you have that many in your bag; they are taken when you hand it in",
    "talk: you press E on that NPC",
    "use: you press E on that block",
    "visit: you stand inside that place (a POI or town part's footprint, or a town); a count above 1 needs different ones",
    "script: a key of your choosing that a Lua script advances (bq.quests.advance)",
};
static_assert(std::size(kObjectiveHelp) == std::size(kObjectiveKinds));

// Merge keys: one undo step per field edit (typing, dragging).
u64 fieldKey(std::string_view quest, std::string_view field)
{
    u64 h = 0x51E57001;
    for (char c : quest) h = h * 131 + static_cast<u8>(c);
    h = h * 131 + '/';
    for (char c : field) h = h * 131 + static_cast<u8>(c);
    return h;
}

std::string str(const QuestJson& o, const char* k)
{
    auto it = o.find(k);
    return it != o.end() && it->is_string() ? it->get<std::string>() : std::string();
}

i64 num(const QuestJson& o, const char* k, i64 fallback)
{
    auto it = o.find(k);
    return it != o.end() && it->is_number() ? it->get<i64>() : fallback;
}

std::string lower(std::string s)
{
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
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

// A combo of ids with a filter box. `value` may be something the list doesn't have (shown as is).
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

std::string uniqueId(const edit::QuestDocument& doc, const std::vector<QuestDef>& others, const std::string& base)
{
    auto taken = [&](const std::string& id)
    { return doc.quest(id) || std::any_of(others.begin(), others.end(), [&](const QuestDef& q)
      { return q.id == id; }); };
    if (!taken(base)) return base;
    for (int i = 2;; ++i)
        if (const std::string id = std::format("{}_{}", base, i); !taken(id)) return id;
}

// The objective's kind (index into kObjectiveKinds), -1 when it has none.
int objectiveKind(const QuestJson& o)
{
    for (int k = 0; k < kObjectiveKindCount; ++k)
        if (o.contains(kObjectiveKinds[k])) return k;
    return -1;
}

} // namespace

QuestTool::QuestTool(const GameContent& c, const vfs::WorkspacePaths& paths) : content(&c), m_paths(paths) { newDocument(); }

void QuestTool::newDocument()
{
    doc.newFile();
    path.clear();
    m_openedFrom.clear();
    m_selected = "new_quest";
    m_revSeen = ~0ull;
}

void QuestTool::nameNew(const std::string& id)
{
    // The file's name, its last path part, is the first quest's id.
    const std::string qid = id.substr(id.find_last_of('/') == std::string::npos ? 0 : id.find_last_of('/') + 1);
    const auto ids = doc.questIds();
    if (ids.size() == 1 && ids.front() != qid && doc.renameQuest(ids.front(), qid))
        doc.set(qid, "name", edit::newQuestJson(qid)["name"]);
    doc.markSaved();
    m_selected = qid;
}

std::string QuestTool::openFile(const std::filesystem::path& file)
{
    std::vector<u8> bytes;
    if (!readFileBytes(file, bytes)) return "can't read " + file.string();
    std::string err;
    if (!doc.load(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), &err)) return err;
    path = file;
    m_openedFrom = vfsName(file);
    const auto ids = doc.questIds();
    m_selected = ids.empty() ? std::string() : ids.front();
    m_revSeen = ~0ull;
    return {};
}

std::string QuestTool::saveFile(const std::filesystem::path& file)
{
    const auto keep = path;
    path = file; // problems() checks against the game's quests outside the file being written
    m_revSeen = ~0ull;
    if (const auto& p = problems(); !p.empty())
    {
        path = keep;
        m_revSeen = ~0ull;
        return "not saved, the game would refuse it: " + p.front();
    }
    if (auto err = writeFileAtomic(file, doc.save()); !err.empty())
    {
        path = keep;
        return err;
    }
    doc.markSaved();
    return {};
}

void QuestTool::applyOptions(const CommandLine& cli)
{
    if (auto q = cli.get("quest")) selectQuest(*q);
}

bool QuestTool::selectQuest(const std::string& id)
{
    if (!doc.quest(id)) return false;
    m_selected = id;
    return true;
}

std::string QuestTool::vfsName(const std::filesystem::path& file) const
{
    if (file.empty()) return {};
    std::error_code ec;
    const std::string rel = std::filesystem::relative(file, m_paths.assetsRoot, ec).generic_string();
    return ec || rel.empty() || rel.starts_with("..") ? std::string() : "assets:/" + rel;
}

std::string QuestTool::sourceName() const
{
    const std::string s = vfsName(path);
    return s.empty() ? m_openedFrom : s;
}

std::vector<QuestDef> QuestTool::otherQuests() const
{
    std::vector<QuestDef> out;
    const std::string self = sourceName();
    for (const auto& q : content->quests.quests())
        if (self.empty() || q.source != self) out.push_back(q);
    return out;
}

const std::vector<std::string>& QuestTool::problems()
{
    if (m_revSeen != doc.revision()) refresh();
    return m_problems;
}

void QuestTool::refresh()
{
    m_revSeen = doc.revision();
    m_problems.clear();
    QuestDatabase db;
    if (!doc.validate(otherQuests(), &content->items, &content->combat, &content->blockRegistry, m_problems, &db, &content->stamps,
            &content->worldgen.towns, &content->factions))
        return;
    // Stage 11: what the game's dialogue and rumors name must still be there (a quest renamed or
    // removed here, or one whose giver changed under a dialogue that offers it).
    std::vector<std::string> talk;
    content->dialogue.validate(&content->combat, &db, &content->factions, &content->items, talk);
    content->rumors.validate(&content->combat, &db, &content->factions, &content->items, talk);
    for (auto& e : talk) m_problems.push_back("dialogue or rumors: " + e);
}

std::vector<std::string> QuestTool::reputationFactions() const
{
    std::vector<std::string> out;
    for (const auto& f : content->factions.factions())
        if (f.reputation) out.push_back(f.id);
    return out;
}

std::vector<std::string> QuestTool::sourceIds(QuestSourceKind kind) const
{
    std::vector<std::string> out;
    switch (kind)
    {
        case QuestSourceKind::Npc:
        case QuestSourceKind::Creature:
            for (const auto& c : content->combat.creatures())
                if (c.npc == (kind == QuestSourceKind::Npc)) out.push_back(c.id);
            break;
        case QuestSourceKind::Block:
            for (size_t i = 1; i < content->blockRegistry.size(); ++i)
                if (const auto& d = content->blockRegistry.def(static_cast<MaterialId>(i)); !d.name.empty()) out.push_back(d.name);
            break;
        case QuestSourceKind::Item:
            for (const auto& it : content->items.items()) out.push_back(it.id);
            break;
        case QuestSourceKind::Org: // Stage 11: the organizations npcs work for
            for (const auto& c : content->combat.creatures())
                if (c.npc && !c.org.empty() && std::find(out.begin(), out.end(), c.org) == out.end()) out.push_back(c.org);
            break;
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<std::string> QuestTool::objectiveIds(ObjectiveKind kind) const
{
    switch (kind)
    {
        case ObjectiveKind::Kill: return sourceIds(QuestSourceKind::Creature);
        case ObjectiveKind::Talk: return sourceIds(QuestSourceKind::Npc);
        case ObjectiveKind::Use: return sourceIds(QuestSourceKind::Block);
        case ObjectiveKind::Visit:
        { // POIs, town parts and town types (no dungeon rooms: they're inside instances)
            std::vector<std::string> out;
            for (const auto& st : content->stamps.stamps())
                if (!st.meta.isDungeonRoom()) out.push_back(st.meta.id);
            for (const auto& t : content->worldgen.towns.towns()) out.push_back(t.id);
            std::sort(out.begin(), out.end());
            out.erase(std::unique(out.begin(), out.end()), out.end());
            return out;
        }
        case ObjectiveKind::Script: return {};
        default: break;
    }
    std::vector<std::string> out = sourceIds(QuestSourceKind::Item);
    for (const auto& p : content->items.parts()) out.push_back(p.id);
    if (kind == ObjectiveKind::Craft)
        for (const auto& g : content->items.gearTemplates()) out.push_back(g.id);
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

// ---- panels ------------------------------------------------------------------------------------

void QuestTool::drawPanels(EditorContext& ctx)
{
    if (!m_selected.empty() && !doc.quest(m_selected))
    { // undone or renamed away
        const auto ids = doc.questIds();
        m_selected = ids.empty() ? std::string() : ids.front();
    }
    drawListPanel(ctx);
    drawQuestPanel(ctx);
    drawProblemsPanel();
    drawChainsPanel();
}

void QuestTool::drawViewport(EditorContext& ctx)
{
    // The dialog a player would see, in the middle where other tabs have the 3D view.
    ImGui::SetNextWindowPos(ImVec2(ctx.viewRect.x + 24.0f, ctx.viewRect.y + 24.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(520.0f, 480.0f), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Quest preview")) drawPreview();
    ImGui::End();
}

void QuestTool::drawListPanel(EditorContext& ctx)
{
    if (ImGui::Begin("Quest list"))
    {
        if (ImGui::Button("+ New"))
        {
            const std::string id = uniqueId(doc, otherQuests(), "new_quest");
            if (doc.addQuest(id)) m_selected = id;
        }
        ImGui::SameLine();
        if (ImGui::Button("Duplicate") && doc.quest(m_selected))
        {
            const std::string id = uniqueId(doc, otherQuests(), m_selected + "_copy");
            if (doc.duplicateQuest(m_selected, id)) m_selected = id;
        }
        ImGui::SameLine();
        if (ImGui::Button("Delete") && doc.quest(m_selected))
        {
            doc.removeQuest(m_selected);
            ctx.status("Deleted " + m_selected + " (Ctrl+Z to undo)");
            m_selected.clear();
        }
        ImGui::SameLine();
        if (ImGui::ArrowButton("##up", ImGuiDir_Up)) doc.moveQuest(m_selected, -1);
        ImGui::SameLine();
        if (ImGui::ArrowButton("##down", ImGuiDir_Down)) doc.moveQuest(m_selected, 1);
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputTextWithHint("##qfilter", "filter", m_filter, sizeof(m_filter));
        const std::string f = lower(m_filter);
        ImGui::BeginChild("##qlist");
        for (const auto& id : doc.questIds())
        {
            const QuestJson* q = doc.quest(id);
            const std::string name = str(*q, "name");
            if (!f.empty() && lower(id + " " + name).find(f) == std::string::npos) continue;
            std::string giver;
            if (auto it = q->find("giver"); it != q->end() && it->is_object() && !it->empty())
                giver = it->begin().key() + " " + (it->begin()->is_string() ? it->begin()->get<std::string>() : std::string());
            if (ImGui::Selectable(std::format("{}##{}", name.empty() ? id : name, id).c_str(), id == m_selected)) m_selected = id;
            if (!giver.empty())
            {
                ImGui::SameLine();
                ImGui::TextDisabled("%s", giver.c_str());
            }
        }
        ImGui::EndChild();
    }
    ImGui::End();
}

void QuestTool::drawQuestPanel(EditorContext& ctx)
{
    if (!ImGui::Begin("Quest"))
    {
        ImGui::End();
        return;
    }
    const QuestJson* qp = doc.quest(m_selected);
    if (!qp)
    {
        ImGui::TextDisabled("No quest selected. + New adds one.");
        ImGui::End();
        return;
    }
    const QuestJson q = *qp; // a copy: edits below replace the document's state
    const std::string id = m_selected;
    auto set = [&](const std::string& key, const QuestJson& v, const char* field = nullptr)
    { doc.set(id, key, v, field ? fieldKey(id, field) : 0); };
    auto done = [&]
    {
        if (ImGui::IsItemDeactivatedAfterEdit()) doc.breakMerge();
    };

    // Id: renamed when the field is left (and the new id is free).
    if (m_idFor != id)
    {
        m_idFor = id;
        m_idEdit = id;
    }
    inputString("Id", m_idEdit);
    if (ImGui::IsItemDeactivated() && m_idEdit != id)
    {
        if (validNewName(m_idEdit) && m_idEdit.find('/') == std::string::npos && uniqueId(doc, otherQuests(), m_idEdit) == m_idEdit &&
            doc.renameQuest(id, m_idEdit))
        {
            m_selected = m_idFor = m_idEdit;
            ImGui::End();
            return;
        }
        ctx.status("Can't rename to '" + m_idEdit + "': taken, or not letters, digits, _ and -");
        m_idEdit = id;
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Unique across every quest file. Saved characters remember quests by id.");

    std::string name = str(q, "name");
    if (inputString("Name", name)) set("name", name, "name");
    done();
    int level = static_cast<int>(num(q, "level", 1));
    if (ImGui::InputInt("Level", &level))
        set("level", level <= 1 ? QuestJson() : QuestJson(std::clamp(level, 1, 100)), "level");
    done();
    bool repeatable = q.value("repeatable", false);
    if (ImGui::Checkbox("Repeatable", &repeatable)) set("repeatable", repeatable ? QuestJson(true) : QuestJson());
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Offered again once handed in");
    ImGui::SameLine();
    bool bounty = q.value("bounty", false);
    if (ImGui::Checkbox("Bounty contract", &bounty)) set("bounty", bounty ? QuestJson(true) : QuestJson());
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Posted on bounty boards (the giver must be a block, a board); done once a rotation, again and again.\nCan't require other quests.");

    // ---- Stage 11: conditions
    ImGui::SeparatorText("Conditions");
    {
        int limit = static_cast<int>(num(q, "time_limit_seconds", 0));
        ImGui::SetNextItemWidth(160.0f);
        if (ImGui::InputInt("Time limit (s)", &limit, 60, 600))
            set("time_limit_seconds", limit <= 0 ? QuestJson() : QuestJson(std::min(limit, static_cast<int>(kMaxQuestTimeLimit))), "time_limit");
        done();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("0: none. Fails if not finished in time; the clock runs while the player is online.");
        if (limit > 0)
        {
            ImGui::SameLine();
            ImGui::TextDisabled("%d:%02d", limit / 60, limit % 60);
        }
        // Requires standing: a faction with reputation and a tier.
        std::string faction, tier;
        if (auto it = q.find("requires_standing"); it != q.end() && it->is_object())
        {
            faction = str(*it, "faction");
            tier = str(*it, "tier");
        }
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Needs standing");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Offered only at this tier or above with the faction");
        ImGui::SameLine();
        std::vector<std::string> factions = reputationFactions();
        factions.insert(factions.begin(), "(none)");
        std::string shown = faction.empty() ? "(none)" : faction;
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.55f);
        if (pickId("##standing_faction", shown, factions))
        {
            if (shown == "(none)") set("requires_standing", QuestJson());
            else
            {
                std::string t = tier;
                if (t.empty() && content->factions.tierIndex("friendly") >= 0) t = "friendly";
                set("requires_standing", QuestJson{{"faction", shown}, {"tier", t}});
            }
        }
        if (!faction.empty())
        {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::BeginCombo("##standing_tier", tier.empty() ? "(tier)" : tier.c_str()))
            {
                for (const auto& t : content->factions.tiers())
                    if (ImGui::Selectable(std::format("{}  (from {})", t.id, t.from).c_str(), t.id == tier))
                        set("requires_standing", QuestJson{{"faction", faction}, {"tier", t.id}});
                ImGui::EndCombo();
            }
        }
    }

    // ---- giver and turn-in
    ImGui::SeparatorText("Giver");
    auto sourceEditor = [&](const char* key, bool optional, std::initializer_list<int> kinds)
    {
        int kind = -1;
        std::string target;
        if (auto it = q.find(key); it != q.end() && it->is_object() && !it->empty())
        {
            for (int k = 0; k < 5; ++k)
                if (it->contains(kSourceKinds[k])) kind = k;
            if (kind >= 0 && (*it)[kSourceKinds[kind]].is_string()) target = (*it)[kSourceKinds[kind]].get<std::string>();
        }
        ImGui::PushID(key);
        std::string preview = kind < 0 ? (optional ? "none (completes by itself)" : "(pick one)") : kSourceKinds[kind];
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.35f);
        if (ImGui::BeginCombo("##kind", preview.c_str()))
        {
            if (optional && ImGui::Selectable("none (completes by itself)", kind < 0)) set(key, QuestJson());
            for (int k : kinds)
            {
                if (ImGui::Selectable(kSourceKinds[k], k == kind) && k != kind)
                {
                    const auto ids = sourceIds(static_cast<QuestSourceKind>(k));
                    set(key, QuestJson{{kSourceKinds[k], ids.empty() ? std::string() : ids.front()}});
                }
            }
            ImGui::EndCombo();
        }
        if (kind >= 0)
        {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(-1.0f);
            if (pickId("##id", target, sourceIds(static_cast<QuestSourceKind>(kind)))) set(key, QuestJson{{kSourceKinds[kind], target}});
        }
        ImGui::PopID();
    };
    sourceEditor("giver", false, {0, 4, 1, 2, 3});
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("npc: press E on it.  creature: kill one.  block: press E on it.  item: read it from the bag.");
    ImGui::PopStyleColor();
    ImGui::SeparatorText("Hand in to");
    sourceEditor("turn_in", true, {0, 4, 2}); // npc, org or block

    // ---- texts
    ImGui::SeparatorText("Texts");
    for (const auto& [key, label, lines] : {std::tuple{"text", "Offer (what the giver says)", 4.0f},
             std::tuple{"progress_text", "Before it's done (empty: a stock line)", 2.0f}, std::tuple{"complete_text", "Handing it in (empty: the offer)", 2.0f}})
    {
        ImGui::TextUnformatted(label);
        std::string s = str(q, key);
        ImGui::PushID(key);
        if (inputString("##t", s, lines)) set(key, s.empty() && std::string_view(key) != "text" ? QuestJson() : QuestJson(s), key);
        done();
        ImGui::PopID();
    }

    // ---- objectives
    ImGui::SeparatorText("Objectives");
    QuestJson objectives = q.contains("objectives") && q["objectives"].is_array() ? q["objectives"] : QuestJson::array();
    int removeAt = -1, moveAt = -1, moveBy = 0;
    for (size_t i = 0; i < objectives.size(); ++i)
    {
        QuestJson& o = objectives[i];
        if (!o.is_object()) continue;
        ImGui::PushID(static_cast<int>(i));
        const int kind = objectiveKind(o);
        std::string target = kind >= 0 && o[kObjectiveKinds[kind]].is_string() ? o[kObjectiveKinds[kind]].get<std::string>() : std::string();
        int count = static_cast<int>(num(o, "count", 1));
        std::string text = str(o, "text");
        auto rebuild = [&](int k, const std::string& t, int c, const std::string& tx)
        {
            QuestJson n = QuestJson::object();
            n[kObjectiveKinds[k]] = t;
            if (c != 1) n["count"] = c;
            if (!tx.empty()) n["text"] = tx;
            for (const auto& [ok, ov] : o.items()) // keys the tab doesn't know, and "party"
                if (objectiveKind(QuestJson{{ok, 0}}) < 0 && ok != "count" && ok != "text") n[ok] = ov;
            // "party" is written only where it differs from the kind's default; collect never shares.
            if (n.contains("party") && (!n["party"].is_boolean() || n["party"].get<bool>() == partySharedByDefault(static_cast<ObjectiveKind>(k)) || static_cast<ObjectiveKind>(k) == ObjectiveKind::Collect))
                n.erase("party");
            objectives[i] = std::move(n);
            set("objectives", objectives, std::format("objective{}", i).c_str());
        };
        ImGui::SetNextItemWidth(90.0f);
        if (ImGui::BeginCombo("##kind", kind >= 0 ? kObjectiveKinds[kind] : "?"))
        {
            for (int k = 0; k < kObjectiveKindCount; ++k)
            {
                if (ImGui::Selectable(kObjectiveKinds[k], k == kind) && k != kind)
                {
                    const auto ids = objectiveIds(static_cast<ObjectiveKind>(k));
                    const bool keep = std::find(ids.begin(), ids.end(), target) != ids.end();
                    const bool visit = static_cast<ObjectiveKind>(k) == ObjectiveKind::Visit;
                    if (static_cast<ObjectiveKind>(k) == ObjectiveKind::Script) rebuild(k, target.empty() ? "my_step" : target, count, text);
                    else rebuild(k, keep ? target : ids.empty() ? std::string() :
                                                                  ids.front(),
                        visit ? std::min(count, static_cast<int>(kMaxVisitCount)) : count, text);
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", kObjectiveHelp[k]);
            }
            ImGui::EndCombo();
        }
        // Line 1: kind and target. Line 2: count, order, remove, the log text.
        if (kind >= 0)
        {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(-1.0f);
            if (static_cast<ObjectiveKind>(kind) == ObjectiveKind::Script)
            { // free text: the key the script passes to bq.quests.advance
                if (inputString("##target", target)) rebuild(kind, target, count, text);
                done();
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("The key a script advances: bq.quests.advance(player, \"%s\")", target.c_str());
            }
            else if (pickId("##target", target, objectiveIds(static_cast<ObjectiveKind>(kind)))) rebuild(kind, target, count, text);
            {
                const bool visit = static_cast<ObjectiveKind>(kind) == ObjectiveKind::Visit;
                ImGui::SetNextItemWidth(90.0f);
                if (ImGui::InputInt("##count", &count, 1, 5)) rebuild(kind, target, std::clamp(count, 1, visit ? static_cast<int>(kMaxVisitCount) : 999), text);
                done();
                if (ImGui::IsItemHovered()) ImGui::SetTooltip(visit ? "How many different places (1..50)" : "How many");
                ImGui::SameLine();
            }
            if (static_cast<ObjectiveKind>(kind) != ObjectiveKind::Collect)
            {
                const bool byDefault = partySharedByDefault(static_cast<ObjectiveKind>(kind));
                bool party = o.contains("party") && o["party"].is_boolean() ? o["party"].get<bool>() : byDefault;
                if (ImGui::Checkbox("party", &party))
                {
                    o["party"] = party;
                    rebuild(kind, target, count, text);
                }
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("Party members within 40 m of whoever makes progress get it too\n(default for %s: %s)", kObjectiveKinds[kind], byDefault ? "on" : "off");
                ImGui::SameLine();
            }
        }
        if (ImGui::ArrowButton("##up", ImGuiDir_Up)) moveAt = static_cast<int>(i), moveBy = -1;
        ImGui::SameLine();
        if (ImGui::ArrowButton("##dn", ImGuiDir_Down)) moveAt = static_cast<int>(i), moveBy = 1;
        ImGui::SameLine();
        if (ImGui::Button("x")) removeAt = static_cast<int>(i);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Remove this objective");
        if (kind >= 0)
        {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::InputTextWithHint("##text", "log text (empty: e.g. \"Kill Wolf\")", text.data(), text.capacity() + 1,
                    ImGuiInputTextFlags_CallbackResize, resizeCallback, &text))
                rebuild(kind, target, count, text);
            done();
        }
        ImGui::PopID();
    }
    if (removeAt >= 0)
    {
        objectives.erase(objectives.begin() + removeAt);
        set("objectives", objectives);
    }
    else if (moveAt >= 0 && moveAt + moveBy >= 0 && moveAt + moveBy < static_cast<int>(objectives.size()))
    {
        std::swap(objectives[static_cast<size_t>(moveAt)], objectives[static_cast<size_t>(moveAt + moveBy)]);
        set("objectives", objectives);
    }
    if (ImGui::Button("+ Objective"))
    {
        const auto ids = objectiveIds(ObjectiveKind::Kill);
        objectives.push_back(QuestJson{{"kill", ids.empty() ? std::string() : ids.front()}});
        set("objectives", objectives);
    }

    // ---- rewards
    ImGui::SeparatorText("Rewards");
    QuestJson rewards = q.contains("rewards") && q["rewards"].is_object() ? q["rewards"] : QuestJson::object();
    auto setRewards = [&](const char* field)
    {
        for (const char* k : {"xp", "gold"})
            if (rewards.contains(k) && rewards[k].is_number() && rewards[k].get<i64>() <= 0) rewards.erase(k);
        for (const char* k : {"items", "gear", "choose_one"})
            if (rewards.contains(k) && rewards[k].is_array() && rewards[k].empty()) rewards.erase(k);
        if (rewards.contains("reputation") && rewards["reputation"].is_object() && rewards["reputation"].empty()) rewards.erase("reputation");
        set("rewards", rewards.empty() ? QuestJson() : rewards, field);
    };
    for (const char* k : {"xp", "gold"})
    {
        int v = static_cast<int>(num(rewards, k, 0));
        ImGui::SetNextItemWidth(160.0f);
        if (ImGui::InputInt(k == std::string_view("xp") ? "XP" : "Gold", &v, 5, 50))
        {
            rewards[k] = std::max(0, v);
            setRewards(k);
        }
        done();
        if (k == std::string_view("xp")) ImGui::SameLine();
    }
    QuestJson items = rewards.contains("items") && rewards["items"].is_array() ? rewards["items"] : QuestJson::array();
    const auto itemIds = objectiveIds(ObjectiveKind::Gather);
    int removeItem = -1;
    for (size_t i = 0; i < items.size(); ++i)
    {
        if (!items[i].is_object()) continue;
        ImGui::PushID(1000 + static_cast<int>(i));
        std::string item = str(items[i], "item");
        int count = static_cast<int>(num(items[i], "count", 1));
        ImGui::SetNextItemWidth(std::max(120.0f, ImGui::GetContentRegionAvail().x - 130.0f));
        if (pickId("##item", item, itemIds))
        {
            items[i]["item"] = item;
            rewards["items"] = items;
            setRewards(nullptr);
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(90.0f);
        if (ImGui::InputInt("##count", &count, 1, 5))
        {
            items[i]["count"] = std::clamp(count, 1, 999);
            rewards["items"] = items;
            setRewards(std::format("reward{}", i).c_str());
        }
        done();
        ImGui::SameLine();
        if (ImGui::Button("x")) removeItem = static_cast<int>(i);
        ImGui::PopID();
    }
    if (removeItem >= 0)
    {
        items.erase(items.begin() + removeItem);
        rewards["items"] = items;
        setRewards(nullptr);
    }
    if (ImGui::Button("+ Item"))
    {
        items.push_back(QuestJson{{"item", itemIds.empty() ? std::string() : itemIds.front()}, {"count", 1}});
        rewards["items"] = items;
        setRewards(nullptr);
    }

    // Gear: a finished piece, built as a workbench would (template, a part and material per slot),
    // with affixes and an upgrade.
    const ItemDatabase& idb = content->items;
    // A template with each required slot filled by its first part in its first material.
    auto defaultGear = [&](const GearDef& g)
    {
        QuestJson parts = QuestJson::object();
        for (const auto& slot : g.parts)
        {
            if (slot.optional || slot.accepts.empty()) continue;
            const PartDef* part = idb.part(slot.accepts.front());
            std::string mat;
            for (const auto& m : idb.materials())
                if (part && part->accepts(m.category) && mat.empty()) mat = m.id;
            parts[slot.name] = slot.accepts.front() + ":" + mat;
        }
        return QuestJson{{"gear", g.id}, {"parts", parts}};
    };
    std::vector<std::string> gearIds;
    for (const auto& g : idb.gearTemplates()) gearIds.push_back(g.id);
    // One piece's parts, affixes and upgrade, edited in place. True when it changed; `merge` names
    // the field being typed in (for one undo step), empty otherwise.
    auto gearBody = [&](QuestJson& gj, const GearDef& gd, std::string& merge, const std::string& mergeName)
    {
        bool any = false;
        QuestJson parts = gj.contains("parts") && gj["parts"].is_object() ? gj["parts"] : QuestJson::object();
        for (const auto& slot : gd.parts)
        {
            ImGui::PushID(slot.name.c_str());
            const std::string cur = parts.contains(slot.name) && parts[slot.name].is_string() ? parts[slot.name].get<std::string>() : std::string();
            const size_t colon = cur.find(':');
            std::string part = colon == std::string::npos ? cur : cur.substr(0, colon);
            std::string mat = colon == std::string::npos ? std::string() : cur.substr(colon + 1);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(std::format("{}{}", slot.name, slot.optional ? " (optional)" : "").c_str());
            ImGui::SameLine(165.0f);
            std::vector<std::string> partIds = slot.accepts;
            if (slot.optional) partIds.insert(partIds.begin(), "(none)");
            std::string shown = part.empty() ? "(none)" : part;
            const float half = std::max(80.0f, (ImGui::GetContentRegionAvail().x - 8.0f) * 0.5f);
            ImGui::SetNextItemWidth(half);
            bool changed = false;
            if (pickId("##part", shown, partIds))
            {
                part = shown == "(none)" ? std::string() : shown;
                changed = true;
            }
            std::vector<std::string> matIds;
            if (const PartDef* pd = idb.part(part))
                for (const auto& m : idb.materials())
                    if (pd->accepts(m.category)) matIds.push_back(m.id);
            if (!part.empty() && (mat.empty() || std::find(matIds.begin(), matIds.end(), mat) == matIds.end()) && !matIds.empty() && changed) mat = matIds.front();
            ImGui::SameLine();
            ImGui::SetNextItemWidth(-1.0f);
            if (!part.empty() && pickId("##mat", mat, matIds)) changed = true;
            if (changed)
            {
                if (part.empty()) parts.erase(slot.name);
                else parts[slot.name] = part + ":" + mat;
                gj["parts"] = parts;
                any = true;
            }
            ImGui::PopID();
        }
        // Affixes that fit this slot, at most two.
        std::vector<std::string> affixIds{"(none)"};
        for (const auto& a : idb.affixes())
            if (a.slots.empty() || std::find(a.slots.begin(), a.slots.end(), gd.slot) != a.slots.end()) affixIds.push_back(a.id);
        QuestJson affixes = gj.contains("affixes") && gj["affixes"].is_array() ? gj["affixes"] : QuestJson::array();
        for (int k = 0; k < kMaxAffixes; ++k)
        {
            ImGui::PushID(k);
            std::string a = k < static_cast<int>(affixes.size()) && affixes[static_cast<size_t>(k)].is_string() ? affixes[static_cast<size_t>(k)].get<std::string>() : "(none)";
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(k == 0 ? "affixes" : "");
            ImGui::SameLine(165.0f);
            ImGui::SetNextItemWidth(-1.0f);
            if (pickId("##affix", a, affixIds))
            {
                std::vector<std::string> list;
                for (const auto& x : affixes)
                    if (x.is_string()) list.push_back(x.get<std::string>());
                if (k < static_cast<int>(list.size())) list[static_cast<size_t>(k)] = a;
                else list.push_back(a);
                std::erase(list, std::string("(none)"));
                if (list.empty()) gj.erase("affixes");
                else gj["affixes"] = list;
                any = true;
            }
            ImGui::PopID();
        }
        int up = static_cast<int>(num(gj, "upgrade", 0));
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("upgrade");
        ImGui::SameLine(165.0f);
        ImGui::SetNextItemWidth(110.0f);
        if (ImGui::InputInt("##upgrade", &up, 1, 1))
        {
            up = std::clamp(up, 0, kMaxUpgrade);
            if (up == 0) gj.erase("upgrade");
            else gj["upgrade"] = up;
            merge = mergeName;
            any = true;
        }
        done();
        return any;
    };
    QuestJson gear = rewards.contains("gear") && rewards["gear"].is_array() ? rewards["gear"] : QuestJson::array();
    auto setGear = [&](const char* field)
    {
        if (gear.empty()) rewards.erase("gear");
        else rewards["gear"] = gear;
        setRewards(field);
    };
    int removeGear = -1;
    for (size_t i = 0; i < gear.size(); ++i)
    {
        if (!gear[i].is_object()) continue;
        ImGui::PushID(2000 + static_cast<int>(i));
        QuestJson& gj = gear[i];
        std::string gid = str(gj, "gear");
        const GearDef* gd = idb.gear(gid);
        ImGui::SetNextItemWidth(std::max(120.0f, ImGui::GetContentRegionAvail().x - 40.0f));
        if (pickId("##gear", gid, gearIds) && idb.gear(gid))
        {
            gj = defaultGear(*idb.gear(gid));
            setGear(nullptr);
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("A gear template; picking another refills its parts");
        ImGui::SameLine();
        if (ImGui::Button("x")) removeGear = static_cast<int>(i);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Remove this gear");
        if (gd)
        {
            ImGui::Indent();
            std::string merge;
            if (gearBody(gj, *gd, merge, std::format("gearup{}", i))) setGear(merge.empty() ? nullptr : merge.c_str());
            ImGui::Unindent();
        }
        ImGui::PopID();
    }
    if (removeGear >= 0)
    {
        gear.erase(gear.begin() + removeGear);
        setGear(nullptr);
    }
    if (ImGui::Button("+ Gear") && !idb.gearTemplates().empty())
    {
        gear.push_back(defaultGear(idb.gearTemplates().front()));
        setGear(nullptr);
    }

    // Stage 11: standing with factions ("reputation": {faction: amount}).
    {
        QuestJson rep = rewards.contains("reputation") && rewards["reputation"].is_object() ? rewards["reputation"] : QuestJson::object();
        const auto factions = reputationFactions();
        std::vector<std::pair<std::string, int>> rows;
        for (const auto& [f, v] : rep.items()) rows.emplace_back(f, v.is_number() ? v.get<int>() : 0);
        bool changed = false;
        const char* field = nullptr;
        int removeRep = -1;
        for (size_t i = 0; i < rows.size(); ++i)
        {
            ImGui::PushID(4000 + static_cast<int>(i));
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted("standing");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(std::max(120.0f, ImGui::GetContentRegionAvail().x - 170.0f));
            std::string f = rows[i].first;
            if (pickId("##faction", f, factions) && f != rows[i].first &&
                std::none_of(rows.begin(), rows.end(), [&](const auto& r)
            { return r.first == f; }))
            {
                rows[i].first = f;
                changed = true;
            }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(120.0f);
            if (ImGui::InputInt("##amount", &rows[i].second, 25, 100))
            {
                rows[i].second = std::clamp(rows[i].second, -10000, 10000);
                changed = true;
                field = "reputation";
            }
            done();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("-10000..10000, not 0; a negative amount costs standing");
            ImGui::SameLine();
            if (ImGui::Button("x")) removeRep = static_cast<int>(i);
            ImGui::PopID();
        }
        if (removeRep >= 0)
        {
            rows.erase(rows.begin() + removeRep);
            changed = true;
        }
        if (ImGui::Button("+ Standing"))
            for (const auto& f : factions)
                if (std::none_of(rows.begin(), rows.end(), [&](const auto& r)
                { return r.first == f; }))
                {
                    rows.emplace_back(f, 100);
                    changed = true;
                    break;
                }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Standing with a faction when it's handed in (or completes)");
        if (changed)
        {
            QuestJson out = QuestJson::object();
            for (const auto& [f, v] : rows) out[f] = v;
            if (out.empty()) rewards.erase("reputation");
            else rewards["reputation"] = out;
            setRewards(field);
        }
    }

    // Stage 11: "choose_one": 2..6 options, each one item stack or one piece of gear; the player
    // picks one when handing it in.
    {
        ImGui::SeparatorText("Choose one (the player picks)");
        QuestJson choices = rewards.contains("choose_one") && rewards["choose_one"].is_array() ? rewards["choose_one"] : QuestJson::array();
        auto setChoices = [&](const char* field)
        {
            if (choices.empty()) rewards.erase("choose_one");
            else rewards["choose_one"] = choices;
            setRewards(field);
        };
        int removeChoice = -1;
        for (size_t i = 0; i < choices.size(); ++i)
        {
            if (!choices[i].is_object()) continue;
            ImGui::PushID(3000 + static_cast<int>(i));
            QuestJson& c = choices[i];
            const bool isGear = c.contains("gear");
            ImGui::SetNextItemWidth(70.0f);
            if (ImGui::BeginCombo("##ckind", isGear ? "gear" : "item"))
            {
                if (ImGui::Selectable("item", !isGear) && isGear) c = QuestJson{{"item", itemIds.empty() ? std::string() : itemIds.front()}, {"count", 1}};
                if (ImGui::Selectable("gear", isGear) && !isGear && !idb.gearTemplates().empty()) c = defaultGear(idb.gearTemplates().front());
                ImGui::EndCombo();
                if (c.contains("gear") != isGear) setChoices(nullptr);
            }
            ImGui::SameLine();
            if (!isGear)
            {
                std::string item = str(c, "item");
                int count = static_cast<int>(num(c, "count", 1));
                ImGui::SetNextItemWidth(std::max(120.0f, ImGui::GetContentRegionAvail().x - 130.0f));
                if (pickId("##item", item, itemIds))
                {
                    c["item"] = item;
                    setChoices(nullptr);
                }
                ImGui::SameLine();
                ImGui::SetNextItemWidth(90.0f);
                if (ImGui::InputInt("##count", &count, 1, 5))
                {
                    c["count"] = std::clamp(count, 1, 999);
                    setChoices(std::format("choice{}", i).c_str());
                }
                done();
                ImGui::SameLine();
                if (ImGui::Button("x")) removeChoice = static_cast<int>(i);
            }
            else
            {
                std::string gid = str(c, "gear");
                const GearDef* gd = idb.gear(gid);
                ImGui::SetNextItemWidth(std::max(120.0f, ImGui::GetContentRegionAvail().x - 40.0f));
                if (pickId("##gear", gid, gearIds) && idb.gear(gid))
                {
                    c = defaultGear(*idb.gear(gid));
                    setChoices(nullptr);
                }
                ImGui::SameLine();
                if (ImGui::Button("x")) removeChoice = static_cast<int>(i);
                if (gd)
                {
                    ImGui::Indent();
                    std::string merge;
                    if (gearBody(c, *gd, merge, std::format("choiceup{}", i))) setChoices(merge.empty() ? nullptr : merge.c_str());
                    ImGui::Unindent();
                }
            }
            ImGui::PopID();
        }
        if (removeChoice >= 0)
        {
            choices.erase(choices.begin() + removeChoice);
            setChoices(nullptr);
        }
        ImGui::BeginDisabled(choices.size() >= kMaxRewardChoices);
        if (ImGui::Button("+ Choice"))
        {
            // The first press adds two: a choice needs at least two options.
            do
                choices.push_back(QuestJson{{"item", itemIds.empty() ? std::string() : itemIds.front()}, {"count", 1}});
            while (choices.size() < 2);
            setChoices(nullptr);
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("2..%zu options, each an item stack or a piece of gear; needs a turn-in (the player picks there)", kMaxRewardChoices);
    }

    // ---- requires
    ImGui::SeparatorText("Requires (done first)");
    std::vector<std::string> all = doc.questIds();
    for (const auto& o : otherQuests()) all.push_back(o.id);
    std::vector<std::string> req;
    if (auto it = q.find("requires"); it != q.end() && it->is_array())
        for (const auto& r : *it)
            if (r.is_string()) req.push_back(r.get<std::string>());
    ImGui::BeginChild("##requires", ImVec2(0, std::min(160.0f, ImGui::GetFrameHeightWithSpacing() * static_cast<float>(all.size()) + 8.0f)), ImGuiChildFlags_Borders);
    for (const auto& other : all)
    {
        if (other == id) continue;
        bool on = std::find(req.begin(), req.end(), other) != req.end();
        if (ImGui::Checkbox(other.c_str(), &on))
        {
            if (on) req.push_back(other);
            else req.erase(std::find(req.begin(), req.end(), other));
            set("requires", req.empty() ? QuestJson() : QuestJson(req));
        }
    }
    ImGui::EndChild();
    ImGui::End();
}

void QuestTool::drawProblemsPanel()
{
    const auto& p = problems();
    if (ImGui::Begin(p.empty() ? "Quest problems###QuestProblems" : std::format("Quest problems ({})###QuestProblems", p.size()).c_str()))
    {
        if (p.empty()) ImGui::TextColored(ImVec4(0.5f, 0.85f, 0.5f, 1.0f), "The game loads this file.");
        for (const auto& e : p) ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.45f, 1.0f), "%s", e.c_str());
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("Checked against the game's creatures, items, blocks, places, factions, dialogue, rumors and %zu quest(s) in other files.",
            otherQuests().size());
        ImGui::PopStyleColor();
    }
    ImGui::End();
}

void QuestTool::drawChainsPanel()
{
    // Stage 11: the file's chains, quests told in chapters (each chapter requires the one before).
    if (!ImGui::Begin("Quest chains"))
    {
        ImGui::End();
        return;
    }
    QuestJson chains = doc.chains();
    std::vector<std::string> all = doc.questIds();
    for (const auto& o : otherQuests()) all.push_back(o.id);
    std::sort(all.begin(), all.end());
    auto chainIdFree = [&](const std::string& cid)
    {
        for (const auto& c : chains)
            if (c.is_object() && str(c, "id") == cid) return false;
        for (const auto& c : content->quests.chains())
            if (c.id == cid && c.source != sourceName()) return false;
        return true;
    };
    int removeAt = -1;
    bool changed = false;
    const char* field = nullptr;
    for (size_t i = 0; i < chains.size(); ++i)
    {
        if (!chains[i].is_object()) continue;
        QuestJson& c = chains[i];
        ImGui::PushID(static_cast<int>(i));
        const std::string cid = str(c, "id");
        std::string name = str(c, "name");
        const bool open = ImGui::TreeNodeEx("##chain", ImGuiTreeNodeFlags_DefaultOpen, "%s", (name.empty() ? cid : name).c_str());
        ImGui::SameLine(ImGui::GetContentRegionAvail().x - 10.0f);
        if (ImGui::SmallButton("x")) removeAt = static_cast<int>(i);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Delete this chain (its quests stay)");
        if (open)
        {
            std::string id = cid;
            if (inputString("Id", id))
            {
                c["id"] = id;
                changed = true;
                field = "chainid";
            }
            if (inputString("Name", name))
            {
                c["name"] = name;
                changed = true;
                field = "chainname";
            }
            QuestJson quests = c.contains("quests") && c["quests"].is_array() ? c["quests"] : QuestJson::array();
            int removeQ = -1, moveQ = -1, moveBy = 0;
            for (size_t k = 0; k < quests.size(); ++k)
            {
                ImGui::PushID(static_cast<int>(k));
                ImGui::AlignTextToFramePadding();
                ImGui::Text("%zu.", k + 1);
                ImGui::SameLine(32.0f);
                std::string qid = quests[k].is_string() ? quests[k].get<std::string>() : std::string();
                ImGui::SetNextItemWidth(std::max(100.0f, ImGui::GetContentRegionAvail().x - 90.0f));
                if (pickId("##q", qid, all))
                {
                    quests[k] = qid;
                    changed = true;
                }
                ImGui::SameLine();
                if (ImGui::ArrowButton("##up", ImGuiDir_Up)) moveQ = static_cast<int>(k), moveBy = -1;
                ImGui::SameLine();
                if (ImGui::ArrowButton("##dn", ImGuiDir_Down)) moveQ = static_cast<int>(k), moveBy = 1;
                ImGui::SameLine();
                if (ImGui::Button("x")) removeQ = static_cast<int>(k);
                ImGui::PopID();
            }
            if (removeQ >= 0)
            {
                quests.erase(quests.begin() + removeQ);
                changed = true;
            }
            else if (moveQ >= 0 && moveQ + moveBy >= 0 && moveQ + moveBy < static_cast<int>(quests.size()))
            {
                std::swap(quests[static_cast<size_t>(moveQ)], quests[static_cast<size_t>(moveQ + moveBy)]);
                changed = true;
            }
            ImGui::BeginDisabled(quests.size() >= kMaxChainChapters || m_selected.empty());
            if (ImGui::Button(std::format("+ Chapter: {}", m_selected).c_str()))
            {
                quests.push_back(m_selected);
                changed = true;
            }
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("Adds the selected quest as the next chapter. It must require the chapter before it.");
            c["quests"] = quests;
            ImGui::TreePop();
        }
        ImGui::PopID();
    }
    if (removeAt >= 0)
    {
        chains.erase(chains.begin() + removeAt);
        changed = true;
        field = nullptr;
    }
    if (ImGui::Button("+ Chain"))
    {
        std::string cid = "new_chain";
        for (int n = 2; !chainIdFree(cid); ++n) cid = std::format("new_chain_{}", n);
        // Starts from the selected quest and the one it requires, when it requires one.
        QuestJson quests = QuestJson::array();
        if (const QuestJson* sq = doc.quest(m_selected))
        {
            if (auto r = sq->find("requires"); r != sq->end() && r->is_array() && !r->empty() && r->front().is_string()) quests.push_back(r->front());
            quests.push_back(m_selected);
        }
        chains.push_back(QuestJson{{"id", cid}, {"name", "New Chain"}, {"quests", quests}});
        changed = true;
        field = nullptr;
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("A chain of 2..%zu quests, shown in the log as chapters", kMaxChainChapters);
    if (changed) doc.setChains(chains, field ? fieldKey("#chains", std::format("{}{}", field, chains.size())) : 0);
    if (chains.empty())
    {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("No chains in this file. A chain tells quests as chapters: each one requires the one before.");
        ImGui::PopStyleColor();
    }
    ImGui::End();
}

void QuestTool::drawPreview()
{
    const QuestJson* qp = doc.quest(m_selected);
    if (!qp)
    {
        ImGui::TextDisabled("No quest selected.");
        return;
    }
    // Read just this quest with the game's reader, for its display names.
    QuestDatabase one;
    std::vector<std::string> errors;
    one.parse(QuestJson{{"quests", QuestJson::array({*qp})}}.dump(), "preview", errors);
    one.orderGearParts(content->items);
    const QuestDef* q = one.find(m_selected);
    if (!q)
    {
        ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.45f, 1.0f), "%s", errors.empty() ? "Can't read this quest." : errors.front().c_str());
        return;
    }
    auto nameOfSource = [&](const QuestSource& s) -> std::string
    {
        if (s.kind == QuestSourceKind::Npc || s.kind == QuestSourceKind::Creature)
            if (const CreatureDef* c = content->combat.creature(s.id)) return c->name;
        if (s.kind == QuestSourceKind::Item) return content->items.displayName(s.id);
        if (s.kind == QuestSourceKind::Org)
            if (const FactionDef* f = content->factions.find(s.id)) return "a member of " + f->name;
        return s.id;
    };
    const ImVec4 ink(0.93f, 0.86f, 0.70f, 1.0f), dim(0.70f, 0.65f, 0.55f, 1.0f), gold(1.0f, 0.82f, 0.30f, 1.0f);
    const float wrap = ImGui::GetContentRegionAvail().x;
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + wrap);
    const char* how[] = {"talk to", "kill a", "press E on a", "read a", "talk to"};
    ImGui::TextColored(dim, "Given when you %s %s%s", how[static_cast<int>(q->giver.kind)], nameOfSource(q->giver).c_str(),
        q->level > 1 ? std::format(", from level {}", q->level).c_str() : "");
    // Stage 11: conditions, the contract mark and the chapter.
    if (q->bounty) ImGui::TextColored(dim, "Bounty contract: posted on boards, done once a rotation");
    if (!q->requiresFaction.empty())
    {
        const FactionDef* f = content->factions.find(q->requiresFaction);
        const int t = content->factions.tierIndex(q->requiresTier);
        ImGui::TextColored(dim, "Needs %s with %s", t >= 0 ? content->factions.tiers()[static_cast<size_t>(t)].name.c_str() : q->requiresTier.c_str(),
            f ? f->name.c_str() : q->requiresFaction.c_str());
    }
    for (const auto& c : doc.chains())
    {
        if (!c.is_object() || !c.contains("quests") || !c["quests"].is_array()) continue;
        const auto& qs = c["quests"];
        for (size_t k = 0; k < qs.size(); ++k)
            if (qs[k] == m_selected)
                ImGui::TextColored(dim, "%s: Chapter %zu of %zu", (str(c, "name").empty() ? str(c, "id") : str(c, "name")).c_str(), k + 1, qs.size());
    }
    ImGui::Separator();
    ImGui::SetWindowFontScale(1.35f);
    ImGui::TextColored(gold, "%s", q->name.c_str());
    ImGui::SetWindowFontScale(1.0f);
    ImGui::Spacing();
    ImGui::TextColored(ink, "%s", q->text.empty() ? "(no offer text)" : q->text.c_str());
    ImGui::Spacing();
    if (q->timeLimit > 0) ImGui::TextColored(dim, "Time limit %u:%02u", q->timeLimit / 60, q->timeLimit % 60);
    ImGui::TextColored(gold, "Objectives");
    if (q->objectives.empty()) ImGui::TextColored(dim, "  Deliver: just hand it in.");
    for (const auto& o : q->objectives)
        ImGui::TextColored(ink, "  %s   0 / %u", objectiveText(o, &content->items, &content->combat).c_str(), o.count);
    ImGui::Spacing();
    if (q->turnIn) ImGui::TextColored(dim, "Hand it in to: %s", nameOfSource(*q->turnIn).c_str());
    else ImGui::TextColored(dim, "Completes by itself when the objectives are met.");
    const std::string rw = rewardText(q->reward, content->items, ",  ", &content->factions);
    if (!rw.empty())
    {
        ImGui::Spacing();
        ImGui::TextColored(gold, "Rewards");
        ImGui::TextColored(ink, "  %s", rw.c_str());
    }
    if (q->turnIn)
    {
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::TextColored(dim, "%s, before it's done:", nameOfSource(*q->turnIn).c_str());
        ImGui::TextColored(ink, "%s", q->progressText.empty() ? "(a stock line)" : q->progressText.c_str());
        ImGui::TextColored(dim, "Handing it in:");
        ImGui::TextColored(ink, "%s", (q->completeText.empty() ? q->text : q->completeText).c_str());
    }
    ImGui::PopTextWrapPos();
}

} // namespace bq::editor
