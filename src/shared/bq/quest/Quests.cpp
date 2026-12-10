#include "bq/quest/Quests.h"

#include "bq/combat/CombatData.h"
#include "bq/items/ItemData.h"
#include "bq/vfs/Vfs.h"
#include "bq/world/BlockRegistry.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <set>

namespace bq
{

using json = nlohmann::json;

const char* nameOf(QuestSourceKind k)
{
    switch (k)
    {
        case QuestSourceKind::Npc: return "npc";
        case QuestSourceKind::Creature: return "creature";
        case QuestSourceKind::Block: return "block";
        case QuestSourceKind::Item: return "item";
    }
    return "?";
}

const char* nameOf(ObjectiveKind k)
{
    switch (k)
    {
        case ObjectiveKind::Kill: return "kill";
        case ObjectiveKind::Gather: return "gather";
        case ObjectiveKind::Craft: return "craft";
        case ObjectiveKind::Collect: return "collect";
        case ObjectiveKind::Talk: return "talk";
        case ObjectiveKind::Use: return "use";
    }
    return "?";
}

namespace
{

constexpr QuestSourceKind kSourceKinds[] = {QuestSourceKind::Npc, QuestSourceKind::Creature, QuestSourceKind::Block, QuestSourceKind::Item};
constexpr ObjectiveKind kObjectiveKinds[] = {ObjectiveKind::Kill, ObjectiveKind::Gather, ObjectiveKind::Craft, ObjectiveKind::Collect, ObjectiveKind::Talk,
    ObjectiveKind::Use};

// {"npc": "town_guard"}: exactly one of the source keys.
std::optional<QuestSource> sourceOf(const json& j, std::string& why)
{
    if (!j.is_object() || j.size() != 1)
    {
        why = "needs exactly one of npc, creature, block or item";
        return std::nullopt;
    }
    for (QuestSourceKind k : kSourceKinds)
        if (j.contains(nameOf(k)))
        {
            QuestSource s{k, j[nameOf(k)].get<std::string>()};
            if (s.id.empty()) break;
            return s;
        }
    why = "needs exactly one of npc, creature, block or item";
    return std::nullopt;
}

} // namespace

void QuestDatabase::parse(std::string_view text, const std::string& sourceName, std::vector<std::string>& errors)
{
    auto err = [&](const std::string& e)
    { errors.push_back(sourceName + ": " + e); };
    try
    {
        const json j = json::parse(text);
        for (const auto& d : j.value("quests", json::array()))
        {
            QuestDef q;
            q.id = d.at("id").get<std::string>();
            q.source = sourceName;
            q.name = d.value("name", q.id);
            q.text = d.value("text", std::string());
            q.progressText = d.value("progress_text", std::string());
            q.completeText = d.value("complete_text", std::string());
            q.level = d.value("level", 1);
            q.repeatable = d.value("repeatable", false);
            std::string why;
            auto giver = sourceOf(d.value("giver", json()), why);
            if (!giver)
            {
                err("quest " + q.id + ": giver " + why);
                continue;
            }
            q.giver = *giver;
            if (d.contains("turn_in") && !d["turn_in"].is_null())
            {
                auto t = sourceOf(d["turn_in"], why);
                if (!t)
                {
                    err("quest " + q.id + ": turn_in " + why);
                    continue;
                }
                if (t->kind != QuestSourceKind::Npc && t->kind != QuestSourceKind::Block)
                {
                    err("quest " + q.id + ": turn_in must be an npc or a block");
                    continue;
                }
                q.turnIn = *t;
            }
            for (const auto& r : d.value("requires", json::array())) q.prerequisites.push_back(r.get<std::string>());
            bool bad = false;
            for (const auto& o : d.value("objectives", json::array()))
            {
                QuestObjective obj;
                int kinds = 0; // exactly one of kill, gather, ...
                for (ObjectiveKind k : kObjectiveKinds)
                    if (o.contains(nameOf(k)))
                    {
                        ++kinds;
                        obj.kind = k;
                        obj.target = o[nameOf(k)].get<std::string>();
                    }
                const int count = o.value("count", 1);
                obj.text = o.value("text", std::string());
                if (kinds != 1 || obj.target.empty() || count < 1 || count > 999)
                {
                    err("quest " + q.id + ": each objective needs one of kill, gather, craft, collect, talk or use, and a count of 1..999");
                    bad = true;
                    break;
                }
                obj.count = static_cast<u32>(count);
                q.objectives.push_back(std::move(obj));
            }
            if (bad) continue;
            if (const json r = d.value("rewards", json::object()); r.is_object())
            {
                q.reward.xp = r.value("xp", 0u);
                q.reward.gold = r.value("gold", u64{0});
                for (const auto& it : r.value("items", json::array()))
                    q.reward.items.push_back({it.at("item").get<std::string>(), it.value("variant", std::string()), it.value("count", 1u)});
            }
            if (q.objectives.empty() && !q.turnIn)
            {
                err("quest " + q.id + ": with no objectives it needs a turn_in");
                continue;
            }
            if (q.level < 1 || q.level > 100)
            {
                err("quest " + q.id + ": level 1..100");
                continue;
            }
            m_quests.push_back(std::move(q));
        }
    }
    catch (const json::exception& e)
    {
        err(e.what());
    }
}

void QuestDatabase::validate(const ItemDatabase* items, const CombatDatabase* combat, const BlockRegistry* blocks, std::vector<std::string>& errors) const
{
    std::set<std::string> ids;
    for (const auto& q : m_quests)
    {
        auto err = [&](const std::string& e)
        { errors.push_back("quest " + q.id + ": " + e); };
        if (!ids.insert(q.id).second) err("defined twice");
        auto checkSource = [&](const QuestSource& s, const char* what)
        {
            switch (s.kind)
            {
                case QuestSourceKind::Npc:
                case QuestSourceKind::Creature:
                    if (combat)
                    {
                        const CreatureDef* c = combat->creature(s.id);
                        if (!c) err(std::string(what) + ": unknown creature '" + s.id + "'");
                        else if (c->npc != (s.kind == QuestSourceKind::Npc))
                            err(std::string(what) + ": '" + s.id + (c->npc ? "' is an npc (use \"npc\")" : "' isn't an npc (use \"creature\")"));
                    }
                    break;
                case QuestSourceKind::Block:
                    if (blocks && !blocks->find(s.id)) err(std::string(what) + ": unknown block '" + s.id + "'");
                    break;
                case QuestSourceKind::Item:
                    if (items && !items->item(s.id)) err(std::string(what) + ": unknown item '" + s.id + "'");
                    break;
            }
        };
        checkSource(q.giver, "giver");
        if (q.turnIn) checkSource(*q.turnIn, "turn_in");
        for (const auto& r : q.prerequisites)
            if (!find(r)) err("requires unknown quest '" + r + "'");
            else if (r == q.id) err("requires itself");
        for (const auto& o : q.objectives)
            switch (o.kind)
            {
                case ObjectiveKind::Kill:
                case ObjectiveKind::Talk:
                    if (combat)
                    {
                        const CreatureDef* c = combat->creature(o.target);
                        if (!c) err(std::string(nameOf(o.kind)) + ": unknown creature '" + o.target + "'");
                        else if (o.kind == ObjectiveKind::Talk && !c->npc) err("talk: '" + o.target + "' isn't an npc");
                        else if (o.kind == ObjectiveKind::Kill && c->npc) err("kill: '" + o.target + "' is an npc");
                    }
                    break;
                case ObjectiveKind::Gather:
                case ObjectiveKind::Collect:
                case ObjectiveKind::Craft:
                    if (items && !items->item(o.target) && !items->part(o.target) && !items->gear(o.target))
                        err(std::string(nameOf(o.kind)) + ": unknown item '" + o.target + "'");
                    break;
                case ObjectiveKind::Use:
                    if (blocks && !blocks->find(o.target)) err("use: unknown block '" + o.target + "'");
                    break;
            }
        if (items)
            for (const auto& it : q.reward.items)
                if (!items->item(it.item) && !items->part(it.item)) err("reward: unknown item '" + it.item + "'");
                else if (it.count < 1) err("reward: count must be at least 1");
    }
}

bool QuestDatabase::load(const vfs::Vfs& vfs, const ItemDatabase* items, const CombatDatabase* combat, const BlockRegistry* blocks, std::string* error)
{
    std::vector<std::string> errors;
    auto files = vfs.list("assets:/data/quests");
    std::sort(files.begin(), files.end());
    for (const auto& path : files)
        if (path.ends_with(".json")) parse(vfs.readText(path).value_or(""), path, errors);
    if (errors.empty()) validate(items, combat, blocks, errors);
    if (!errors.empty())
    {
        if (error) *error = errors.front();
        return false;
    }
    return true;
}

const QuestDef* QuestDatabase::find(std::string_view id) const
{
    for (const auto& q : m_quests)
        if (q.id == id) return &q;
    return nullptr;
}

std::vector<const QuestDef*> QuestDatabase::givenBy(QuestSourceKind kind, std::string_view id) const
{
    std::vector<const QuestDef*> out;
    for (const auto& q : m_quests)
        if (q.giver.is(kind, id)) out.push_back(&q);
    return out;
}

std::vector<const QuestDef*> QuestDatabase::turnedInAt(QuestSourceKind kind, std::string_view id) const
{
    std::vector<const QuestDef*> out;
    for (const auto& q : m_quests)
        if (q.turnIn && q.turnIn->is(kind, id)) out.push_back(&q);
    return out;
}

bool QuestDatabase::blockMatters(std::string_view block) const
{
    for (const auto& q : m_quests)
    {
        if (q.giver.is(QuestSourceKind::Block, block) || (q.turnIn && q.turnIn->is(QuestSourceKind::Block, block))) return true;
        for (const auto& o : q.objectives)
            if (o.kind == ObjectiveKind::Use && o.target == block) return true;
    }
    return false;
}

std::string objectiveText(const QuestObjective& o, const ItemDatabase* items, const CombatDatabase* combat)
{
    if (!o.text.empty()) return o.text;
    std::string what = o.target;
    if (o.kind == ObjectiveKind::Kill || o.kind == ObjectiveKind::Talk)
    {
        if (const CreatureDef* c = combat ? combat->creature(o.target) : nullptr) what = c->name;
    }
    else if (o.kind != ObjectiveKind::Use && items)
    {
        if (const GearDef* g = items->gear(o.target)) what = g->name;
        else what = items->displayName(o.target);
    }
    switch (o.kind)
    {
        case ObjectiveKind::Kill: return "Kill " + what;
        case ObjectiveKind::Gather: return "Gather " + what;
        case ObjectiveKind::Craft: return "Craft " + what;
        case ObjectiveKind::Collect: return "Bring " + what;
        case ObjectiveKind::Talk: return "Speak with the " + what;
        case ObjectiveKind::Use: return "Use the " + what;
    }
    return what;
}

// ---- the log ----------------------------------------------------------------------------------

const ActiveQuest* QuestLog::find(std::string_view id) const
{
    for (const auto& a : active)
        if (a.id == id) return &a;
    return nullptr;
}

bool QuestLog::isDone(std::string_view id) const { return std::binary_search(done.begin(), done.end(), id, std::less<>()); }

std::string QuestLog::offerBlocker(const QuestDef& q, int level) const
{
    if (find(q.id)) return "You're already on that quest";
    if (!q.repeatable && isDone(q.id)) return "You've already done that";
    if (level < q.level) return "Come back at level " + std::to_string(q.level);
    for (const auto& r : q.prerequisites)
        if (!isDone(r)) return "Not yet";
    if (active.size() >= kMaxActive) return "Your quest log is full";
    return {};
}

bool QuestLog::accept(const QuestDef& q)
{
    if (find(q.id) || active.size() >= kMaxActive) return false;
    active.push_back({q.id, std::vector<u32>(q.objectives.size(), 0)});
    return true;
}

bool QuestLog::abandon(std::string_view id)
{
    const auto it = std::find_if(active.begin(), active.end(), [&](const ActiveQuest& a) { return a.id == id; });
    if (it == active.end()) return false;
    active.erase(it);
    return true;
}

bool QuestLog::progress(const QuestDatabase& db, ObjectiveKind kind, std::string_view target, u32 n)
{
    bool changed = false;
    for (auto& a : active)
    {
        const QuestDef* q = db.find(a.id);
        if (!q) continue;
        for (size_t i = 0; i < q->objectives.size() && i < a.progress.size(); ++i)
        {
            const QuestObjective& o = q->objectives[i];
            if (o.kind != kind || o.target != target || kind == ObjectiveKind::Collect || a.progress[i] >= o.count) continue;
            a.progress[i] = std::min(o.count, a.progress[i] + n);
            changed = true;
        }
    }
    return changed;
}

u32 QuestLog::count(const QuestDef& q, const ActiveQuest& a, size_t i, const Inventory* bag) const
{
    if (i >= q.objectives.size()) return 0;
    const QuestObjective& o = q.objectives[i];
    if (o.kind == ObjectiveKind::Collect) return bag ? std::min(o.count, bag->count(o.target)) : 0;
    return i < a.progress.size() ? std::min(o.count, a.progress[i]) : 0;
}

bool QuestLog::objectivesMet(const QuestDef& q, const ActiveQuest& a, const Inventory* bag) const
{
    for (size_t i = 0; i < q.objectives.size(); ++i)
        if (count(q, a, i, bag) < q.objectives[i].count) return false;
    return true;
}

void QuestLog::complete(const QuestDef& q)
{
    abandon(q.id);
    if (!q.repeatable && !isDone(q.id)) done.insert(std::upper_bound(done.begin(), done.end(), q.id), q.id);
}

std::string QuestLog::toJson() const
{
    json j = json::object();
    json act = json::array();
    for (const auto& a : active) act.push_back({{"id", a.id}, {"progress", a.progress}});
    j["active"] = std::move(act);
    j["done"] = done;
    return j.dump();
}

QuestLog QuestLog::fromJson(std::string_view text, const QuestDatabase& db)
{
    QuestLog log;
    if (text.empty()) return log;
    try
    {
        const json j = json::parse(text);
        for (const auto& a : j.value("active", json::array()))
        {
            const std::string id = a.value("id", std::string());
            const QuestDef* q = db.find(id);
            if (!q || log.find(id) || log.active.size() >= kMaxActive) continue;
            ActiveQuest aq{id, std::vector<u32>(q->objectives.size(), 0)};
            const json p = a.value("progress", json::array());
            for (size_t i = 0; i < aq.progress.size() && i < p.size(); ++i)
                if (p[i].is_number_unsigned()) aq.progress[i] = std::min(q->objectives[i].count, p[i].get<u32>());
            log.active.push_back(std::move(aq));
        }
        for (const auto& d : j.value("done", json::array()))
            if (d.is_string() && db.find(d.get<std::string>())) log.done.push_back(d.get<std::string>());
        std::sort(log.done.begin(), log.done.end());
        log.done.erase(std::unique(log.done.begin(), log.done.end()), log.done.end());
    }
    catch (const json::exception&)
    {
        return {};
    }
    return log;
}

} // namespace bq
