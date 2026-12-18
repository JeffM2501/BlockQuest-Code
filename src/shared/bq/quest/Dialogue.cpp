#include "bq/quest/Dialogue.h"

#include "bq/combat/CombatData.h"
#include "bq/combat/Factions.h"
#include "bq/core/DayClock.h"
#include "bq/items/Inventory.h"
#include "bq/items/ItemData.h"
#include "bq/quest/Quests.h"
#include "bq/vfs/Vfs.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <map>
#include <set>

namespace bq
{

using json = nlohmann::json;

const char* nameOf(DialogueQuestState s)
{
    switch (s)
    {
        case DialogueQuestState::None: return "none";
        case DialogueQuestState::Active: return "active";
        case DialogueQuestState::Ready: return "ready";
        case DialogueQuestState::Done: return "done";
        case DialogueQuestState::Available: return "available";
    }
    return "?";
}

const char* nameOf(DialogueActionKind k)
{
    switch (k)
    {
        case DialogueActionKind::Services: return "services";
        case DialogueActionKind::Shop: return "shop";
        case DialogueActionKind::AcceptQuest: return "accept_quest";
        case DialogueActionKind::Script: return "script";
        case DialogueActionKind::Charter: return "charter";
        case DialogueActionKind::Hall: return "hall";
        case DialogueActionKind::Respec: return "respec";
    }
    return "?";
}

// ---- conditions -------------------------------------------------------------------------------

bool DialogueCondition::empty() const
{
    return minLevel == 0 && maxLevel == 0 && cls.empty() && quest.empty() && faction.empty() && !hours && item.empty() && negated.empty();
}

bool DialogueCondition::holds(const DialogueContext& ctx) const
{
    if (minLevel > 0 && ctx.level < minLevel) return false;
    if (maxLevel > 0 && ctx.level > maxLevel) return false;
    if (!cls.empty() && ctx.cls != cls) return false;
    if (!quest.empty())
    {
        const QuestDef* q = ctx.quests ? ctx.quests->find(quest) : nullptr;
        const ActiveQuest* a = ctx.log ? ctx.log->find(quest) : nullptr;
        const bool done = ctx.log && ctx.log->isDone(quest);
        bool ok = false;
        switch (questState)
        {
            case DialogueQuestState::None: ok = !a && !done; break;
            case DialogueQuestState::Active: ok = a != nullptr; break;
            case DialogueQuestState::Ready: ok = a && q && ctx.log->objectivesMet(*q, *a, ctx.bag); break;
            case DialogueQuestState::Done: ok = done; break;
            case DialogueQuestState::Available: ok = q && ctx.log && ctx.log->offerBlocker(*q, ctx.level).empty(); break;
        }
        if (!ok) return false;
    }
    if (!faction.empty())
    {
        const i32 s = ctx.standing ? ctx.standing(faction) : 0;
        if (!ctx.factions || !ctx.factions->reaches(s, tier)) return false;
    }
    if (hours && !inHours(ctx.hour, hours->first, hours->second)) return false;
    if (!item.empty() && (!ctx.bag || ctx.bag->count(item) < itemCount)) return false;
    for (const auto& n : negated)
        if (n.holds(ctx)) return false;
    return true;
}

// ---- the file ---------------------------------------------------------------------------------

namespace
{

std::optional<DialogueCondition> conditionOf(const json& j, std::string& why)
{
    DialogueCondition c;
    if (j.is_null()) return c;
    if (!j.is_object())
    {
        why = "a condition must be an object";
        return std::nullopt;
    }
    static const std::set<std::string> keys{"level", "max_level", "class", "quest", "state", "standing", "hours", "item", "count", "not"};
    for (const auto& [k, _] : j.items())
        if (!keys.contains(k))
        {
            why = "unknown condition '" + k + "'";
            return std::nullopt;
        }
    c.minLevel = j.value("level", 0);
    c.maxLevel = j.value("max_level", 0);
    c.cls = j.value("class", std::string());
    c.quest = j.value("quest", std::string());
    if (j.contains("state") && c.quest.empty())
    {
        why = "state needs a quest";
        return std::nullopt;
    }
    if (!c.quest.empty())
    {
        const std::string s = j.value("state", std::string("done"));
        bool found = false;
        for (auto st : {DialogueQuestState::None, DialogueQuestState::Active, DialogueQuestState::Ready, DialogueQuestState::Done, DialogueQuestState::Available})
            if (s == nameOf(st))
            {
                c.questState = st;
                found = true;
            }
        if (!found)
        {
            why = "quest state '" + s + "' is not none, active, ready, done or available";
            return std::nullopt;
        }
    }
    if (j.contains("standing"))
    {
        const json& s = j["standing"];
        c.faction = s.value("faction", std::string());
        c.tier = s.value("tier", std::string());
        if (c.faction.empty() || c.tier.empty())
        {
            why = "standing needs a faction and a tier";
            return std::nullopt;
        }
    }
    if (j.contains("hours"))
    {
        const json& h = j["hours"];
        if (!h.is_array() || h.size() != 2 || !h[0].is_number() || !h[1].is_number() || h[0].get<double>() < 0 || h[0].get<double>() > 24 ||
            h[1].get<double>() < 0 || h[1].get<double>() > 24)
        {
            why = "hours must be [from, to], each 0..24";
            return std::nullopt;
        }
        c.hours = std::pair{h[0].get<double>(), h[1].get<double>()};
    }
    c.item = j.value("item", std::string());
    c.itemCount = j.value("count", 1u);
    if (j.contains("count") && c.item.empty())
    {
        why = "count needs an item";
        return std::nullopt;
    }
    if (c.minLevel < 0 || c.maxLevel < 0 || (c.maxLevel > 0 && c.maxLevel < c.minLevel) || c.itemCount < 1)
    {
        why = "levels and counts must be positive (max_level at least level)";
        return std::nullopt;
    }
    if (j.contains("not"))
    {
        auto n = conditionOf(j["not"], why);
        if (!n) return std::nullopt;
        c.negated.push_back(std::move(*n));
    }
    return c;
}

std::optional<DialogueAction> actionOf(const json& j, std::string& why)
{
    if (j.is_string())
    {
        const std::string s = j.get<std::string>();
        if (s == "services") return DialogueAction{DialogueActionKind::Services, {}};
        if (s == "shop") return DialogueAction{DialogueActionKind::Shop, {}};
        if (s == "charter") return DialogueAction{DialogueActionKind::Charter, {}};
        if (s == "hall") return DialogueAction{DialogueActionKind::Hall, {}};
        if (s == "respec") return DialogueAction{DialogueActionKind::Respec, {}};
        why = "unknown action '" + s + "'";
        return std::nullopt;
    }
    if (j.is_object() && j.size() == 1)
    {
        const auto it = j.begin();
        const std::string& k = it.key();
        const json& v = it.value();
        if (v.is_string() && !v.get<std::string>().empty())
        {
            if (k == "accept_quest") return DialogueAction{DialogueActionKind::AcceptQuest, v.get<std::string>()};
            if (k == "script") return DialogueAction{DialogueActionKind::Script, v.get<std::string>()};
        }
    }
    why = "an action is \"services\", \"shop\", {\"accept_quest\": id} or {\"script\": key}";
    return std::nullopt;
}

// The ids a condition names must exist.
template <typename Err>
void checkConditionRefs(const DialogueCondition& c, const std::string& where, Err& err, const CombatDatabase* combat, const QuestDatabase* quests,
    const FactionDatabase* factions, const ItemDatabase* items)
{
    if (!c.cls.empty() && combat && !combat->cls(c.cls)) err(where + ": unknown class '" + c.cls + "'");
    if (!c.quest.empty() && quests && !quests->find(c.quest)) err(where + ": unknown quest '" + c.quest + "'");
    if (!c.faction.empty() && factions)
    {
        if (const FactionDef* f = factions->find(c.faction); !f || !f->reputation) err(where + ": '" + c.faction + "' is no faction with reputation");
        if (factions->tierIndex(c.tier) < 0) err(where + ": unknown standing tier '" + c.tier + "'");
    }
    if (!c.item.empty() && items && !items->item(c.item)) err(where + ": unknown item '" + c.item + "'");
    for (const auto& n : c.negated) checkConditionRefs(n, where, err, combat, quests, factions, items);
}

} // namespace

void DialogueDatabase::parse(std::string_view text, const std::string& sourceName, std::vector<std::string>& errors)
{
    try
    {
        const json j = json::parse(text);
        for (const auto& d : j.value("dialogues", json::array()))
        {
            DialogueDef def;
            def.id = d.at("id").get<std::string>();
            def.source = sourceName;
            auto err = [&](const std::string& e)
            { errors.push_back(sourceName + ": dialogue " + def.id + ": " + e); };
            std::string why;
            for (const auto& n : d.value("npcs", json::array())) def.npcs.push_back(n.get<std::string>());
            if (def.npcs.empty()) err("needs at least one npc in \"npcs\"");
            const json start = d.value("start", json());
            if (start.is_string()) def.start.push_back({{}, start.get<std::string>()});
            else if (start.is_array())
                for (const auto& s : start)
                {
                    auto c = conditionOf(s.value("if", json()), why);
                    if (!c) err("start: " + why);
                    else def.start.push_back({std::move(*c), s.value("node", std::string())});
                }
            if (def.start.empty()) err("needs a start node (\"start\": id or [{\"if\": ..., \"node\": id}])");
            const json nodes = d.value("nodes", json::object()); // (kept: items() doesn't hold the json alive)
            for (const auto& [nid, n] : nodes.items())
            {
                DialogueNode node;
                node.id = nid;
                node.text = n.value("text", std::string());
                if (node.text.empty() || node.text.size() > kMaxDialogueText) err("node " + nid + ": text must be 1.." + std::to_string(kMaxDialogueText) + " characters");
                for (const auto& c : n.value("choices", json::array()))
                {
                    DialogueChoice ch;
                    ch.text = c.value("text", std::string());
                    if (ch.text.empty() || ch.text.size() > kMaxDialogueChoiceText)
                        err("node " + nid + ": a choice's text must be 1.." + std::to_string(kMaxDialogueChoiceText) + " characters");
                    ch.next = c.value("next", std::string());
                    auto w = conditionOf(c.value("if", json()), why);
                    if (!w) err("node " + nid + ": " + why);
                    else ch.when = std::move(*w);
                    for (const auto& a : c.value("do", json::array()))
                        if (auto act = actionOf(a, why)) ch.actions.push_back(std::move(*act));
                        else err("node " + nid + ": " + why);
                    node.choices.push_back(std::move(ch));
                }
                if (node.choices.size() > kMaxDialogueChoices) err("node " + nid + ": more than " + std::to_string(kMaxDialogueChoices) + " choices");
                def.nodes.push_back(std::move(node));
            }
            m_dialogues.push_back(std::move(def));
        }
    }
    catch (const std::exception& e)
    {
        errors.push_back(sourceName + ": " + e.what());
    }
}

void DialogueDatabase::validate(const CombatDatabase* combat, const QuestDatabase* quests, const FactionDatabase* factions, const ItemDatabase* items,
    std::vector<std::string>& errors) const
{
    std::set<std::string> ids;
    std::map<std::string, std::string> npcOwner;
    for (const auto& d : m_dialogues)
    {
        auto err = [&](const std::string& e)
        { errors.push_back("dialogue " + d.id + ": " + e); };
        if (!ids.insert(d.id).second) err("defined twice");
        for (const auto& n : d.npcs)
        {
            if (combat)
            {
                const CreatureDef* c = combat->creature(n);
                if (!c) err("unknown creature '" + n + "'");
                else if (!c->npc) err("'" + n + "' isn't an npc");
            }
            if (auto [it, fresh] = npcOwner.emplace(n, d.id); !fresh) err("'" + n + "' already talks through dialogue " + it->second);
        }
        auto checkCondition = [&](const DialogueCondition& c, const std::string& where, auto&)
        { checkConditionRefs(c, where, err, combat, quests, factions, items); };
        for (const auto& s : d.start)
        {
            if (!d.node(s.node)) err("start: unknown node '" + s.node + "'");
            checkCondition(s.when, "start", checkCondition);
        }
        std::set<std::string> nodeIds;
        for (const auto& n : d.nodes)
        {
            if (!nodeIds.insert(n.id).second) err("node " + n.id + " defined twice");
            if (n.choices.empty()) err("node " + n.id + ": needs at least one choice (one with no \"next\" ends the talk)");
            for (const auto& c : n.choices)
            {
                const std::string where = "node " + n.id + " \"" + c.text + "\"";
                if (!c.next.empty() && !d.node(c.next)) err(where + ": unknown node '" + c.next + "'");
                checkCondition(c.when, where, checkCondition);
                for (size_t i = 0; i < c.actions.size(); ++i)
                {
                    const DialogueAction& a = c.actions[i];
                    if (a.kind == DialogueActionKind::AcceptQuest && quests && !quests->find(a.arg)) err(where + ": accept_quest: unknown quest '" + a.arg + "'");
                    else if (a.kind == DialogueActionKind::AcceptQuest && quests && quests->find(a.arg)->bounty)
                        err(where + ": accept_quest: '" + a.arg + "' is a bounty contract (taken from a board)");
                    if ((a.kind == DialogueActionKind::Services || a.kind == DialogueActionKind::Shop || a.kind == DialogueActionKind::Charter || a.kind == DialogueActionKind::Hall ||
                            a.kind == DialogueActionKind::Respec) &&
                        (i + 1 != c.actions.size() || !c.next.empty()))
                        err(where + ": \"" + std::string(nameOf(a.kind)) + "\" opens another window: it must be the last action, with no \"next\"");
                }
            }
        }
    }
}

bool DialogueDatabase::load(const vfs::Vfs& vfs, const CombatDatabase* combat, const QuestDatabase* quests, const FactionDatabase* factions,
    const ItemDatabase* items, std::string* error)
{
    std::vector<std::string> errors;
    auto files = vfs.list("assets:/data/dialogue");
    std::sort(files.begin(), files.end());
    for (const auto& path : files)
        if (path.ends_with(".json")) parse(vfs.readText(path).value_or(""), path, errors);
    if (errors.empty()) validate(combat, quests, factions, items, errors);
    if (!errors.empty())
    {
        if (error) *error = errors.front();
        return false;
    }
    return true;
}

const DialogueNode* DialogueDef::node(std::string_view nodeId) const
{
    for (const auto& n : nodes)
        if (n.id == nodeId) return &n;
    return nullptr;
}

const DialogueNode* DialogueDef::opening(const DialogueContext& ctx) const
{
    for (const auto& s : start)
        if (s.when.holds(ctx)) return node(s.node);
    return nullptr;
}

const DialogueDef* DialogueDatabase::find(std::string_view id) const
{
    for (const auto& d : m_dialogues)
        if (d.id == id) return &d;
    return nullptr;
}

const DialogueDef* DialogueDatabase::forNpc(std::string_view creature) const
{
    for (const auto& d : m_dialogues)
        if (std::find(d.npcs.begin(), d.npcs.end(), creature) != d.npcs.end()) return &d;
    return nullptr;
}

// ---- rumors -----------------------------------------------------------------------------------

void RumorDatabase::parse(std::string_view text, const std::string& sourceName, std::vector<std::string>& errors)
{
    try
    {
        const json j = json::parse(text);
        for (const auto& d : j.value("rumors", json::array()))
        {
            RumorDef r;
            r.id = d.at("id").get<std::string>();
            r.source = sourceName;
            auto err = [&](const std::string& e)
            { errors.push_back(sourceName + ": rumor " + r.id + ": " + e); };
            if (r.id.empty() || r.id.size() > 64) err("the id must be 1..64 characters");
            r.text = d.value("text", std::string());
            if (r.text.empty() || r.text.size() > kMaxRumorText) err("text must be 1.." + std::to_string(kMaxRumorText) + " characters");
            if (d.contains("where"))
            {
                r.where = 0;
                for (const auto& w : d["where"])
                {
                    const std::string s = w.is_string() ? w.get<std::string>() : std::string();
                    if (s == "townsfolk") r.where |= kRumorTownsfolk;
                    else if (s == "tavern") r.where |= kRumorTavern;
                    else if (s == "market") r.where |= kRumorMarket;
                    else err("where: '" + s + "' is not townsfolk, tavern or market");
                }
                if (r.where == 0) err("where names no place");
            }
            std::string why;
            if (auto c = conditionOf(d.value("if", json()), why)) r.when = std::move(*c);
            else err(why);
            if (d.contains("lead"))
            {
                const json& l = d["lead"];
                r.leadQuest = l.value("quest", std::string());
                r.leadText = l.value("text", std::string());
                if (r.leadText.empty() || r.leadText.size() > 200) err("lead needs a text of 1..200 characters");
            }
            m_rumors.push_back(std::move(r));
        }
    }
    catch (const std::exception& e)
    {
        errors.push_back(sourceName + ": " + e.what());
    }
}

void RumorDatabase::validate(const CombatDatabase* combat, const QuestDatabase* quests, const FactionDatabase* factions, const ItemDatabase* items,
    std::vector<std::string>& errors) const
{
    std::set<std::string> ids;
    for (const auto& r : m_rumors)
    {
        auto err = [&](const std::string& e)
        { errors.push_back("rumor " + r.id + ": " + e); };
        if (!ids.insert(r.id).second) err("defined twice");
        checkConditionRefs(r.when, "if", err, combat, quests, factions, items);
        if (!r.leadQuest.empty() && quests && !quests->find(r.leadQuest)) err("lead: unknown quest '" + r.leadQuest + "'");
    }
}

bool RumorDatabase::load(const vfs::Vfs& vfs, const CombatDatabase* combat, const QuestDatabase* quests, const FactionDatabase* factions,
    const ItemDatabase* items, std::string* error)
{
    std::vector<std::string> errors;
    auto files = vfs.list("assets:/data/rumors");
    std::sort(files.begin(), files.end());
    for (const auto& path : files)
        if (path.ends_with(".json")) parse(vfs.readText(path).value_or(""), path, errors);
    if (errors.empty()) validate(combat, quests, factions, items, errors);
    if (!errors.empty())
    {
        if (error) *error = errors.front();
        return false;
    }
    return true;
}

const RumorDef* RumorDatabase::find(std::string_view id) const
{
    for (const auto& r : m_rumors)
        if (r.id == id) return &r;
    return nullptr;
}

bool RumorDatabase::leadOpen(const RumorDef& r, const QuestLog& log)
{
    if (r.leadText.empty()) return false;
    return r.leadQuest.empty() || (!log.find(r.leadQuest) && !log.isDone(r.leadQuest));
}

std::vector<const RumorDef*> RumorDatabase::hearable(const DialogueContext& ctx, u8 places, const std::vector<std::string>& heard) const
{
    std::vector<const RumorDef*> out;
    for (const auto& r : m_rumors)
    {
        if ((r.where & places) == 0 || std::binary_search(heard.begin(), heard.end(), r.id)) continue;
        if (!r.leadQuest.empty() && ctx.log && (ctx.log->find(r.leadQuest) || ctx.log->isDone(r.leadQuest))) continue; // old news
        if (r.when.holds(ctx)) out.push_back(&r);
    }
    return out;
}

std::string dialogueText(std::string_view text, std::string_view playerName)
{
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size();)
        if (text.substr(i, 6) == "{name}")
        {
            out += playerName;
            i += 6;
        }
        else out += text[i++];
    return out;
}

} // namespace bq
