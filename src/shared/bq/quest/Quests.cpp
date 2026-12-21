#include "bq/quest/Quests.h"

#include "bq/combat/CombatData.h"
#include "bq/combat/Factions.h"
#include "bq/items/ItemData.h"
#include "bq/vfs/Vfs.h"
#include "bq/world/BlockRegistry.h"
#include "bq/worldgen/StampLibrary.h"
#include "bq/worldgen/TownData.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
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
        case QuestSourceKind::Org: return "org";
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
        case ObjectiveKind::Visit: return "visit";
        case ObjectiveKind::Script: return "script";
    }
    return "?";
}

bool partySharedByDefault(ObjectiveKind k)
{
    return k == ObjectiveKind::Kill || k == ObjectiveKind::Visit || k == ObjectiveKind::Talk || k == ObjectiveKind::Use;
}

namespace
{

constexpr QuestSourceKind kSourceKinds[] = {QuestSourceKind::Npc, QuestSourceKind::Creature, QuestSourceKind::Block, QuestSourceKind::Item, QuestSourceKind::Org};
constexpr ObjectiveKind kObjectiveKinds[] = {ObjectiveKind::Kill, ObjectiveKind::Gather, ObjectiveKind::Craft, ObjectiveKind::Collect, ObjectiveKind::Talk,
    ObjectiveKind::Use, ObjectiveKind::Visit, ObjectiveKind::Script};

// {"npc": "town_guard"}: exactly one of the source keys.
std::optional<QuestSource> sourceOf(const json& j, std::string& why)
{
    if (!j.is_object() || j.size() != 1)
    {
        why = "needs exactly one of npc, org, creature, block or item";
        return std::nullopt;
    }
    for (QuestSourceKind k : kSourceKinds)
        if (j.contains(nameOf(k)))
        {
            QuestSource s{k, j[nameOf(k)].get<std::string>()};
            if (s.id.empty()) break;
            return s;
        }
    why = "needs exactly one of npc, org, creature, block or item";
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
            q.bounty = d.value("bounty", false); // Stage 11: a contract is done once a rotation, again and again
            if (q.bounty) q.repeatable = true;
            if (d.contains("time_limit_seconds"))
            {
                const i64 t = d["time_limit_seconds"].get<i64>();
                if (t < 1 || t > static_cast<i64>(kMaxQuestTimeLimit))
                {
                    err("quest " + q.id + ": time_limit_seconds must be 1.." + std::to_string(kMaxQuestTimeLimit));
                    continue;
                }
                q.timeLimit = static_cast<u32>(t);
            }
            if (const json rs = d.value("requires_standing", json::object()); !rs.empty())
            {
                q.requiresFaction = rs.value("faction", std::string());
                q.requiresTier = rs.value("tier", std::string());
                if (q.requiresFaction.empty() || q.requiresTier.empty()) err("quest " + q.id + ": requires_standing needs a faction and a tier");
            }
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
                if (t->kind != QuestSourceKind::Npc && t->kind != QuestSourceKind::Org && t->kind != QuestSourceKind::Block)
                {
                    err("quest " + q.id + ": turn_in must be an npc, an org or a block");
                    continue;
                }
                q.turnIn = *t;
            }
            if (d.contains("turn_in_mode"))
            {
                if (!d["turn_in_mode"].is_string())
                {
                    err("quest " + q.id + ": turn_in_mode must be 'any' or 'giver_only'");
                    continue;
                }
                const std::string mode = d["turn_in_mode"].get<std::string>();
                if (mode == "any") q.turnInMode = TurnInMode::Any;
                else if (mode == "giver_only") q.turnInMode = TurnInMode::GiverOnly;
                else
                {
                    err("quest " + q.id + ": turn_in_mode must be 'any' or 'giver_only'");
                    continue;
                }
            }
            if (q.turnInMode == TurnInMode::GiverOnly && !q.turnIn)
            {
                err("quest " + q.id + ": turn_in_mode 'giver_only' needs a turn_in");
                continue;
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
                    err("quest " + q.id + ": each objective needs one of kill, gather, craft, collect, talk, use, visit or script, and a count of 1..999");
                    bad = true;
                    break;
                }
                if (obj.kind == ObjectiveKind::Visit && count > static_cast<int>(kMaxVisitCount))
                {
                    err("quest " + q.id + ": a visit objective's count is 1.." + std::to_string(kMaxVisitCount) + " (different places)");
                    bad = true;
                    break;
                }
                obj.count = static_cast<u32>(count);
                obj.party = o.value("party", partySharedByDefault(obj.kind));
                if (obj.kind == ObjectiveKind::Collect && obj.party)
                {
                    err("quest " + q.id + ": a collect objective can't be shared with the party (each bag counts)");
                    bad = true;
                    break;
                }
                q.objectives.push_back(std::move(obj));
            }
            if (bad) continue;
            if (const json r = d.value("rewards", json::object()); r.is_object())
            {
                q.reward.xp = r.value("xp", 0u);
                q.reward.gold = r.value("gold", u64{0});
                const json rep = r.value("reputation", json::object()); // kept alive for items()
                for (const auto& [faction, v] : rep.items())
                {
                    const i32 delta = v.get<i32>();
                    if (delta == 0 || delta < -10000 || delta > 10000) err("quest " + q.id + ": reputation for " + faction + " must be -10000..10000 and not 0");
                    else q.reward.reputation.emplace_back(faction, delta);
                }
                auto itemOf = [](const json& it) -> ItemStack
                { return {it.at("item").get<std::string>(), it.value("variant", std::string()), it.value("count", 1u)}; };
                // {"gear": id, "parts": {slot: "part:material"}, ...}; false (and an error) if a part is malformed.
                auto gearOf = [&](const json& g, GearInstance& gi)
                {
                    gi.gear = g.at("gear").get<std::string>();
                    gi.upgrade = g.value("upgrade", 0);
                    const json parts = g.value("parts", json::object());
                    for (const auto& [slot, v] : parts.items())
                    {
                        const std::string pm = v.get<std::string>();
                        const size_t colon = pm.find(':');
                        if (colon == std::string::npos || colon == 0 || colon + 1 == pm.size())
                        {
                            err("quest " + q.id + ": reward gear " + gi.gear + ": part " + slot + " must be \"part:material\", not \"" + pm + "\"");
                            return false;
                        }
                        gi.parts.push_back({slot, pm.substr(0, colon), pm.substr(colon + 1)});
                    }
                    for (const auto& a : g.value("affixes", json::array())) gi.affixes.push_back(a.get<std::string>());
                    return true;
                };
                for (const auto& it : r.value("items", json::array())) q.reward.items.push_back(itemOf(it));
                for (const auto& g : r.value("gear", json::array()))
                {
                    GearInstance gi;
                    if (!gearOf(g, gi))
                    {
                        bad = true;
                        break;
                    }
                    q.reward.gear.push_back(std::move(gi));
                }
                if (bad) continue;
                // Stage 11: one of these, the player's pick.
                const json choices = r.value("choose_one", json::array());
                if (!choices.empty() && (choices.size() < 2 || choices.size() > kMaxRewardChoices))
                {
                    err("quest " + q.id + ": choose_one needs 2.." + std::to_string(kMaxRewardChoices) + " options");
                    continue;
                }
                for (const auto& c : choices)
                {
                    QuestReward option;
                    if (c.is_object() && c.contains("item") && !c.contains("gear")) option.items.push_back(itemOf(c));
                    else if (c.is_object() && c.contains("gear") && !c.contains("item"))
                    {
                        GearInstance gi;
                        if (!gearOf(c, gi))
                        {
                            bad = true;
                            break;
                        }
                        option.gear.push_back(std::move(gi));
                    }
                    else
                    {
                        err("quest " + q.id + ": each choose_one option is {\"item\": ...} or {\"gear\": ...}");
                        bad = true;
                        break;
                    }
                    q.reward.chooseOne.push_back(std::move(option));
                }
                if (bad) continue;
            }
            if (!q.reward.chooseOne.empty() && !q.turnIn)
            {
                err("quest " + q.id + ": choose_one needs a turn_in (the player picks when handing it in)");
                continue;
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
            add(std::move(q));
        }
        // Stage 11: chains of quests, told in chapters.
        for (const auto& c : j.value("chains", json::array()))
        {
            QuestChain ch;
            ch.id = c.at("id").get<std::string>();
            ch.name = c.value("name", prettyId(ch.id));
            ch.source = sourceName;
            for (const auto& qid : c.value("quests", json::array())) ch.quests.push_back(qid.get<std::string>());
            if (ch.id.empty() || ch.id.size() > 64 || ch.name.empty() || ch.quests.size() < 2 || ch.quests.size() > kMaxChainChapters)
            {
                err("chain " + ch.id + ": needs an id (1..64 characters), a name and 2.." + std::to_string(kMaxChainChapters) + " quests");
                continue;
            }
            m_chains.push_back(std::move(ch));
        }
    }
    catch (const json::exception& e)
    {
        err(e.what());
    }
}

void QuestDatabase::add(QuestDef q)
{
    for (const auto& o : q.objectives) m_anyVisits |= o.kind == ObjectiveKind::Visit;
    m_quests.push_back(std::move(q));
}

void QuestDatabase::validate(const ItemDatabase* items, const CombatDatabase* combat, const BlockRegistry* blocks, std::vector<std::string>& errors,
    const StampLibrary* stamps, const TownDatabase* towns) const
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
                case QuestSourceKind::Org:
                    if (combat && std::none_of(combat->creatures().begin(), combat->creatures().end(), [&](const CreatureDef& c)
                    { return c.npc && c.org == s.id; }))
                        err(std::string(what) + ": no npc works for the org '" + s.id + "'");
                    break;
            }
        };
        checkSource(q.giver, "giver");
        if (q.turnIn) checkSource(*q.turnIn, "turn_in");
        if (q.bounty && q.giver.kind != QuestSourceKind::Block) err("a bounty contract is given by a block (a bounty board)");
        if (q.bounty && !q.prerequisites.empty()) err("a bounty contract can't require other quests");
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
                case ObjectiveKind::Visit:
                    if ((stamps || towns) && !(stamps && stamps->find(o.target)) && !(towns && towns->find(o.target)))
                        err("visit: unknown place '" + o.target + "' (a stamp or a town type)");
                    else if (stamps && !(towns && towns->find(o.target)))
                        if (const CookedStamp* st = stamps->find(o.target); st && st->meta.isDungeonRoom())
                            err("visit: '" + o.target + "' is a dungeon room (visit its entrance)");
                    break;
                case ObjectiveKind::Script: break; // any key: scripts advance it
            }
        if (!items) continue;
        std::vector<const ItemStack*> rewardItems;
        std::vector<const GearInstance*> rewardGear;
        for (const auto& it : q.reward.items) rewardItems.push_back(&it);
        for (const auto& g : q.reward.gear) rewardGear.push_back(&g);
        for (const auto& option : q.reward.chooseOne) // Stage 11
        {
            for (const auto& it : option.items) rewardItems.push_back(&it);
            for (const auto& g : option.gear) rewardGear.push_back(&g);
        }
        for (const ItemStack* it : rewardItems)
            if (!items->item(it->item) && !items->part(it->item)) err("reward: unknown item '" + it->item + "'");
            else if (it->count < 1) err("reward: count must be at least 1");
        for (const GearInstance* gp : rewardGear)
        { // the same rules as assembling it at a workbench and adding runes and upgrades
            const GearInstance& g = *gp;
            const GearDef* gd = items->gear(g.gear);
            if (!gd)
            {
                err("reward: unknown gear '" + g.gear + "'");
                continue;
            }
            const std::string what = "reward " + g.gear + ": ";
            for (const auto& p : g.parts)
            {
                const auto slot = std::find_if(gd->parts.begin(), gd->parts.end(), [&](const GearPartSlot& s)
                { return s.name == p.slot; });
                const PartDef* part = items->part(p.part);
                const MaterialDef* mat = items->material(p.material);
                if (slot == gd->parts.end()) err(what + "it has no part slot '" + p.slot + "'");
                else if (!part) err(what + "unknown part '" + p.part + "'");
                else if (std::find(slot->accepts.begin(), slot->accepts.end(), p.part) == slot->accepts.end())
                    err(what + "the " + p.slot + " slot doesn't take '" + p.part + "'");
                else if (!mat) err(what + "unknown material '" + p.material + "'");
                else if (!part->accepts(mat->category)) err(what + part->name + " can't be made of " + mat->name);
            }
            for (const auto& s : gd->parts)
                if (!s.optional && std::none_of(g.parts.begin(), g.parts.end(), [&](const GearPartInstance& p)
                { return p.slot == s.name; }))
                    err(what + "needs a " + s.name);
            if (g.affixes.size() > static_cast<size_t>(kMaxAffixes)) err(what + "at most " + std::to_string(kMaxAffixes) + " affixes");
            for (size_t i = 0; i < g.affixes.size(); ++i)
            {
                const AffixDef* a = items->affix(g.affixes[i]);
                if (!a) err(what + "unknown affix '" + g.affixes[i] + "'");
                else if (!a->slots.empty() && std::find(a->slots.begin(), a->slots.end(), gd->slot) == a->slots.end())
                    err(what + "'" + a->id + "' doesn't go on that slot");
                else if (std::find(g.affixes.begin(), g.affixes.begin() + static_cast<std::ptrdiff_t>(i), g.affixes[i]) != g.affixes.begin() + static_cast<std::ptrdiff_t>(i))
                    err(what + "'" + a->id + "' twice");
            }
            if (g.upgrade < 0 || g.upgrade > kMaxUpgrade) err(what + "upgrade 0.." + std::to_string(kMaxUpgrade));
        }
    }
    // Stage 11: chains. Each quest in one chain at most; each chapter requires the one before.
    std::set<std::string> chainIds, chained;
    for (const auto& c : m_chains)
    {
        auto err = [&](const std::string& e)
        { errors.push_back("chain " + c.id + ": " + e); };
        if (!chainIds.insert(c.id).second) err("defined twice");
        for (size_t i = 0; i < c.quests.size(); ++i)
        {
            const QuestDef* q = find(c.quests[i]);
            if (!q)
            {
                err("unknown quest '" + c.quests[i] + "'");
                continue;
            }
            if (!chained.insert(q->id).second) err("'" + q->id + "' is already a chapter of a chain");
            if (q->repeatable) err("'" + q->id + "' is repeatable (a chapter is done once)");
            if (i > 0 && std::find(q->prerequisites.begin(), q->prerequisites.end(), c.quests[i - 1]) == q->prerequisites.end())
                err("'" + q->id + "' (chapter " + std::to_string(i + 1) + ") must require '" + c.quests[i - 1] + "'");
        }
    }
}

void QuestDatabase::validateFactions(const FactionDatabase& factions, std::vector<std::string>& errors) const
{
    for (const auto& q : m_quests)
    {
        if (!q.requiresFaction.empty())
        {
            if (const FactionDef* f = factions.find(q.requiresFaction); !f || !f->reputation)
                errors.push_back("quest " + q.id + ": requires_standing names '" + q.requiresFaction + "', no faction with reputation");
            if (factions.tierIndex(q.requiresTier) < 0) errors.push_back("quest " + q.id + ": requires_standing tier '" + q.requiresTier + "' is no standing tier");
        }
        for (const auto& [faction, delta] : q.reward.reputation)
            if (const FactionDef* f = factions.find(faction); !f || !f->reputation)
                errors.push_back("quest " + q.id + ": reputation reward names '" + faction + "', no faction with reputation");
    }
}

bool QuestDatabase::load(const vfs::Vfs& vfs, const ItemDatabase* items, const CombatDatabase* combat, const BlockRegistry* blocks, std::string* error,
    const StampLibrary* stamps, const TownDatabase* towns)
{
    std::vector<std::string> errors;
    auto files = vfs.list("assets:/data/quests");
    std::sort(files.begin(), files.end());
    for (const auto& path : files)
        if (path.ends_with(".json")) parse(vfs.readText(path).value_or(""), path, errors);
    if (errors.empty()) validate(items, combat, blocks, errors, stamps, towns);
    if (errors.empty() && items) orderGearParts(*items);
    if (!errors.empty())
    {
        if (error) *error = errors.front();
        return false;
    }
    return true;
}

void QuestDatabase::orderGearParts(const ItemDatabase& items)
{
    for (auto& q : m_quests)
    {
        std::vector<GearInstance*> all;
        for (auto& g : q.reward.gear) all.push_back(&g);
        for (auto& option : q.reward.chooseOne)
            for (auto& g : option.gear) all.push_back(&g);
        for (GearInstance* gp : all)
            if (GearInstance& g = *gp; const GearDef* gd = items.gear(g.gear))
            {
                auto rank = [&](const GearPartInstance& p)
                {
                    for (size_t i = 0; i < gd->parts.size(); ++i)
                        if (gd->parts[i].name == p.slot) return i;
                    return gd->parts.size();
                };
                std::stable_sort(g.parts.begin(), g.parts.end(), [&](const GearPartInstance& a, const GearPartInstance& b)
                { return rank(a) < rank(b); });
            }
    }
}

const QuestChain* QuestDatabase::chainOf(std::string_view quest, size_t* chapter) const
{
    for (const auto& c : m_chains)
        for (size_t i = 0; i < c.quests.size(); ++i)
            if (c.quests[i] == quest)
            {
                if (chapter) *chapter = i + 1;
                return &c;
            }
    return nullptr;
}

const QuestDef* QuestDatabase::find(std::string_view id) const
{
    for (const auto& q : m_quests)
        if (q.id == id) return &q;
    return nullptr;
}

std::vector<const QuestDef*> QuestDatabase::givenBy(QuestSourceKind kind, std::string_view id, std::string_view org) const
{
    std::vector<const QuestDef*> out;
    for (const auto& q : m_quests)
        if (q.giver.reachedBy(kind, id, org)) out.push_back(&q);
    return out;
}

std::vector<const QuestDef*> QuestDatabase::turnedInAt(QuestSourceKind kind, std::string_view id, std::string_view org) const
{
    std::vector<const QuestDef*> out;
    for (const auto& q : m_quests)
        if (q.turnIn && q.turnIn->reachedBy(kind, id, org)) out.push_back(&q);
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

std::string rewardText(const QuestReward& r, const ItemDatabase& items, const char* sep, const FactionDatabase* factions)
{
    std::string out;
    auto add = [&](const std::string& s)
    { out += (out.empty() ? "" : sep) + s; };
    if (r.xp) add(std::to_string(r.xp) + " XP");
    if (r.gold) add(std::to_string(r.gold) + " gold");
    for (const auto& it : r.items) add(std::to_string(it.count) + " x " + items.displayName(it.item, it.variant));
    for (const auto& g : r.gear) add(gearName(g, items));
    for (const auto& [faction, delta] : r.reputation)
    {
        const FactionDef* f = factions ? factions->find(faction) : nullptr;
        add((delta > 0 ? "+" : "") + std::to_string(delta) + " " + (f ? f->name : faction));
    }
    if (!r.chooseOne.empty()) // Stage 11
    {
        std::string options;
        for (const auto& o : r.chooseOne) options += (options.empty() ? "" : " / ") + rewardText(o, items, sep, factions);
        add("one of: " + options);
    }
    return out;
}

std::string prettyId(std::string_view id)
{
    std::string s(id);
    for (char& c : s)
        if (c == '_') c = ' ';
    if (!s.empty()) s[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(s[0])));
    return s;
}

std::string objectiveText(const QuestObjective& o, const ItemDatabase* items, const CombatDatabase* combat)
{
    if (!o.text.empty()) return o.text;
    std::string what = o.target;
    if (o.kind == ObjectiveKind::Kill || o.kind == ObjectiveKind::Talk)
    {
        if (const CreatureDef* c = combat ? combat->creature(o.target) : nullptr) what = c->name;
    }
    else if (o.kind == ObjectiveKind::Script) what = prettyId(o.target);
    else if (o.kind == ObjectiveKind::Use || o.kind == ObjectiveKind::Visit)
    { // "the bone pile"
        what = prettyId(o.target);
        what[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(what[0])));
    }
    else if (items)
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
        case ObjectiveKind::Visit:
            if (o.count == 1) return "Find the " + what;
            return "Find " + std::to_string(o.count) + " different " + what + (what.ends_with('s') ? "es" : "s");
        case ObjectiveKind::Script: return what;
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
    active.push_back({q.id, std::vector<u32>(q.objectives.size(), 0), {}, q.timeLimit});
    return true;
}

bool QuestLog::abandon(std::string_view id)
{
    const auto it = std::find_if(active.begin(), active.end(), [&](const ActiveQuest& a)
    { return a.id == id; });
    if (it == active.end()) return false;
    active.erase(it);
    return true;
}

bool QuestLog::progress(const QuestDatabase& db, ObjectiveKind kind, std::string_view target, u32 n, bool viaParty)
{
    bool changed = false;
    for (auto& a : active)
    {
        const QuestDef* q = db.find(a.id);
        if (!q) continue;
        for (size_t i = 0; i < q->objectives.size() && i < a.progress.size(); ++i)
        {
            const QuestObjective& o = q->objectives[i];
            if (o.kind != kind || o.target != target || kind == ObjectiveKind::Collect || kind == ObjectiveKind::Visit || a.progress[i] >= o.count ||
                (viaParty && !o.party))
                continue;
            a.progress[i] = std::min(o.count, a.progress[i] + n);
            changed = true;
        }
    }
    return changed;
}

bool QuestLog::visit(const QuestDatabase& db, std::string_view target, u64 place, bool viaParty)
{
    bool changed = false;
    for (auto& a : active)
    {
        const QuestDef* q = db.find(a.id);
        if (!q) continue;
        for (size_t i = 0; i < q->objectives.size() && i < a.progress.size(); ++i)
        {
            const QuestObjective& o = q->objectives[i];
            if (o.kind != ObjectiveKind::Visit || o.target != target || a.progress[i] >= o.count || (viaParty && !o.party)) continue;
            if (a.visited.size() <= i) a.visited.resize(i + 1);
            auto& seen = a.visited[i];
            if (std::find(seen.begin(), seen.end(), place) != seen.end()) continue; // counted already
            seen.push_back(place);
            ++a.progress[i];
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

bool QuestLog::setProgress(const QuestDef& q, size_t i, u32 value)
{
    auto it = std::find_if(active.begin(), active.end(), [&](const ActiveQuest& a)
    { return a.id == q.id; });
    if (it == active.end() || i >= q.objectives.size() || i >= it->progress.size() || q.objectives[i].kind == ObjectiveKind::Collect) return false;
    value = std::min(value, q.objectives[i].count);
    if (it->progress[i] == value) return false;
    it->progress[i] = value;
    if (i < it->visited.size() && it->visited[i].size() > value) it->visited[i].resize(value); // lowered: forget the latest places
    return true;
}

void QuestLog::complete(const QuestDef& q)
{
    abandon(q.id);
    if (!q.repeatable && !isDone(q.id)) done.insert(std::upper_bound(done.begin(), done.end(), q.id), q.id);
}

std::vector<std::string> QuestLog::runClock(u32 seconds)
{
    std::vector<std::string> failed;
    for (auto& a : active)
        if (a.timeLeft > 0)
        {
            a.timeLeft = a.timeLeft > seconds ? a.timeLeft - seconds : 0;
            if (a.timeLeft == 0) failed.push_back(a.id);
        }
    for (const auto& id : failed) abandon(id);
    return failed;
}

bool QuestLog::contractDone(std::string_view id, u64 rotation) const
{
    auto it = contracts.find(id);
    return it != contracts.end() && it->second == rotation;
}

void QuestLog::markContract(const std::string& id, u64 rotation)
{
    std::erase_if(contracts, [&](const auto& e)
    { return e.second < rotation; });
    contracts[id] = rotation;
}

void QuestLog::hear(const std::string& rumor)
{
    if (!hasHeard(rumor)) heard.insert(std::upper_bound(heard.begin(), heard.end(), rumor), rumor);
}

std::string QuestLog::toJson() const
{
    json j = json::object();
    json act = json::array();
    for (const auto& a : active)
    {
        json e = {{"id", a.id}, {"progress", a.progress}};
        if (std::any_of(a.visited.begin(), a.visited.end(), [](const auto& v)
        { return !v.empty(); })) e["visited"] = a.visited;
        if (a.timeLeft > 0) e["time_left"] = a.timeLeft; // Stage 11
        if (a.hasGiverPos) e["giver_pos"] = {a.giverX, a.giverZ};
        act.push_back(std::move(e));
    }
    j["active"] = std::move(act);
    j["done"] = done;
    if (!heard.empty()) j["heard"] = heard; // Stage 11
    if (!contracts.empty())
    { // Stage 11: bounty contracts done, by rotation
        json k = json::object();
        for (const auto& [id, rotation] : contracts) k[id] = rotation;
        j["contracts"] = std::move(k);
    }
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
            // The places each visit objective counted (only as many as its progress).
            const json v = a.value("visited", json::array());
            for (size_t i = 0; i < aq.progress.size() && i < v.size(); ++i)
            {
                if (q->objectives[i].kind != ObjectiveKind::Visit || !v[i].is_array()) continue;
                if (aq.visited.size() <= i) aq.visited.resize(i + 1);
                for (const auto& k : v[i])
                    if (k.is_number_unsigned() && aq.visited[i].size() < aq.progress[i] &&
                        std::find(aq.visited[i].begin(), aq.visited[i].end(), k.get<u64>()) == aq.visited[i].end())
                        aq.visited[i].push_back(k.get<u64>());
            }
            if (q->timeLimit > 0) // Stage 11: what was left (a full clock if it's newly timed)
            {
                const json t = a.value("time_left", json());
                aq.timeLeft = t.is_number_unsigned() ? std::clamp(t.get<u32>(), 1u, q->timeLimit) : q->timeLimit;
            }
            if (const auto gp = a.find("giver_pos"); gp != a.end() && gp->is_array() && gp->size() == 2 &&
                (*gp)[0].is_number() && (*gp)[1].is_number())
            {
                aq.hasGiverPos = true;
                aq.giverX = (*gp)[0].get<f32>();
                aq.giverZ = (*gp)[1].get<f32>();
            }
            log.active.push_back(std::move(aq));
        }
        for (const auto& d : j.value("done", json::array()))
            if (d.is_string() && db.find(d.get<std::string>())) log.done.push_back(d.get<std::string>());
        std::sort(log.done.begin(), log.done.end());
        log.done.erase(std::unique(log.done.begin(), log.done.end()), log.done.end());
        for (const auto& h : j.value("heard", json::array())) // rumors: kept even if no longer in the data (harmless)
            if (h.is_string() && !h.get<std::string>().empty() && h.get<std::string>().size() <= 64 && log.heard.size() < 1024) log.heard.push_back(h.get<std::string>());
        std::sort(log.heard.begin(), log.heard.end());
        log.heard.erase(std::unique(log.heard.begin(), log.heard.end()), log.heard.end());
        if (const auto k = j.find("contracts"); k != j.end() && k->is_object()) // Stage 11: bounty contracts done
            for (auto it = k->begin(); it != k->end(); ++it)
                if (const QuestDef* q = db.find(it.key()); q && q->bounty && it.value().is_number_unsigned()) log.contracts[q->id] = it.value().get<u64>();
    }
    catch (const json::exception&)
    {
        return {};
    }
    return log;
}

} // namespace bq
