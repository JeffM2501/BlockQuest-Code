// GameServer: quests (docs/QUESTS.md). The log lives on the player and is saved with the
// character; the client is told the whole log whenever it changes (QuestLogState) and gets a
// dialog (QuestOffer) when it talks to an NPC, uses a block, reads an item or kills a mob that
// has quests. Accepting and handing in only work from the dialog that was sent, while its giver
// is still in reach.
#include "bq/sim/GameServer.h"

#include "bq/core/Log.h"
#include "bq/script/ScriptHost.h"
#include "bq/worldgen/TownPlanner.h"

#include <sol/sol.hpp>

#include <glm/geometric.hpp>

#include <algorithm>
#include <cctype>
#include <format>

namespace bq::sim
{

namespace
{

constexpr float kTalkRange = 5.0f;          // to start talking to an NPC
constexpr float kTalkKeep = 8.0f;           // walking farther away closes the dialog
constexpr double kKillOfferSeconds = 120.0; // a quest a kill offered stays open this long
constexpr double kBagWarnSeconds = 15.0;    // "make room" for a quest that completes by itself
constexpr double kVisitEvery = 0.5;         // how often visit objectives look where players are
constexpr float kQuestPartyRange = 40.0f;   // party members this close share progress (as for kills)

net::ActionResult fail(const net::PlayerAction& a, std::string msg) { return {a.requestId, false, std::move(msg)}; }
net::ActionResult done(const net::PlayerAction& a, std::string msg = {}) { return {a.requestId, true, std::move(msg)}; }

} // namespace

// ---- the dialog -------------------------------------------------------------------------------

bool GameServer::questOfferInRange(const Player& p) const
{
    const auto& o = p.quests.offer;
    if (!o.open) return false;
    switch (o.source)
    {
        case QuestSourceKind::Npc:
        {
            const entt::entity e = entityOf(o.entity);
            if (e == entt::null || !m_reg.valid(e)) return false;
            const Combatant* c = m_reg.try_get<Combatant>(e);
            const Creature* cr = m_reg.try_get<Creature>(e);
            return c && cr && cr->def && cr->def->id == o.id && c->realm == p.realm && glm::length(c->position - p.sim.state.position) <= kTalkKeep;
        }
        case QuestSourceKind::Creature: return m_now - o.at < kKillOfferSeconds;
        case QuestSourceKind::Block:
        {
            if (!inReach(p, o.cell)) return false;
            const Realm& r = realmOf(p);
            const Voxel v = r.world->voxelAt(o.cell.x, o.cell.y, o.cell.z);
            return !v.isEmpty() && m_content.blockRegistry.def(v.material()).name == o.id;
        }
        case QuestSourceKind::Item:
        {
            const auto* st = Inventory::isBag(o.slot) ? std::get_if<ItemStack>(&p.inv.at(o.slot)) : nullptr;
            return st && st->item == o.id;
        }
        case QuestSourceKind::Org: return false; // org quests are offered through their npcs (source Npc)
    }
    return false;
}

bool GameServer::matchesTurnIn(const Player& p, const QuestDef& q, const ActiveQuest& active) const
{
    const auto& o = p.quests.offer;
    if (!q.turnIn || !q.turnIn->reachedBy(o.source, o.id, o.org)) return false;
    if (q.turnInMode != TurnInMode::GiverOnly || !active.hasGiverPos) return true;
    constexpr float kGiverMatchRange = 16.0f; // allows slight NPC patrol drift while distinguishing other towns
    if (o.source == QuestSourceKind::Npc)
    {
        const entt::entity e = entityOf(o.entity);
        if (e == entt::null || !m_reg.valid(e)) return false;
        const Combatant* c = m_reg.try_get<Combatant>(e);
        if (!c) return false;
        return std::hypot(c->position.x - active.giverX, c->position.z - active.giverZ) <= kGiverMatchRange;
    }
    if (o.source == QuestSourceKind::Block)
    {
        return std::hypot((static_cast<float>(o.cell.x) + 0.5f) - active.giverX,
                   (static_cast<float>(o.cell.z) + 0.5f) - active.giverZ) <= kGiverMatchRange;
    }
    return false;
}

bool GameServer::sendQuestOffer(Player& p, const std::string& speaker, bool shop, bool bind, bool caravan, bool heals, bool artificer)
{
    const auto& o = p.quests.offer;
    const QuestDatabase& db = m_content.quests;
    const QuestLog& log = p.quests.log;
    net::QuestOffer m;
    m.source = static_cast<u8>(o.source);
    m.entity = o.entity;
    m.cell = o.cell;
    m.slot = o.slot;
    m.name = speaker;
    m.shop = shop;
    m.bind = bind;
    if (bind && p.bind.set) m.boundTo = p.bind.name;
    m.caravan = caravan;
    m.heals = heals;
    if (heals) m.healReadyIn = static_cast<u16>(std::clamp(std::ceil(p.priestReadyAt - m_now), 0.0, 65535.0));
    m.artificer = artificer;
    auto add = [&](const QuestDef& q, net::QuestOfferState s)
    {
        for (const auto& e : m.entries)
            if (e.quest == q.id) return;
        m.entries.push_back({q.id, s});
    };
    // Hand-ins first, then what's on offer, then reminders of quests this giver set you on.
    const bool canTurnIn = o.source == QuestSourceKind::Npc || o.source == QuestSourceKind::Block;
    if (canTurnIn)
        for (const QuestDef* q : db.turnedInAt(o.source, o.id, o.org))
            if (const ActiveQuest* a = log.find(q->id); a && log.objectivesMet(*q, *a, &p.inv) && matchesTurnIn(p, *q, *a))
                add(*q, net::QuestOfferState::TurnIn);
    for (const QuestDef* q : db.givenBy(o.source, o.id, o.org))
        if (log.offerBlocker(*q, p.level).empty() && standingBlocker(p, q->requiresFaction, q->requiresTier).empty() && // Stage 11
            contractBlocker(p, *q).empty())
            add(*q, net::QuestOfferState::Offer);
    if (o.source != QuestSourceKind::Creature)
    {
        if (canTurnIn)
            for (const QuestDef* q : db.turnedInAt(o.source, o.id, o.org))
                if (log.find(q->id)) add(*q, net::QuestOfferState::InProgress);
        for (const QuestDef* q : db.givenBy(o.source, o.id, o.org))
            if (log.find(q->id)) add(*q, net::QuestOfferState::InProgress);
    }
    if (m.entries.empty() && !bind && !caravan && !heals && !artificer) return false; // binders, Caravan Masters, priests and Artificers always talk
    m_host.send(p.clientId, net::Channel::Control, net::encode(m), true);
    return true;
}

// ---- progress ---------------------------------------------------------------------------------

bool GameServer::questProgressOne(Player& p, ObjectiveKind kind, const std::string& target, u32 n, bool viaParty)
{
    if (n == 0 || p.quests.log.active.empty()) return false;
    if (!p.quests.log.progress(m_content.quests, kind, target, n, viaParty)) return false;
    p.quests.dirty = true;
    saveCharacter(p);
    return true;
}

bool GameServer::questProgress(Player& p, ObjectiveKind kind, const std::string& target, u32 n)
{
    const bool mine = questProgressOne(p, kind, target, n, false);
    if (n > 0 && p.party)
        for (Player* m : partyMembersNear(p, kQuestPartyRange)) questProgressOne(*m, kind, target, n, true);
    return mine;
}

void GameServer::questVisit(Player& p, const std::string& target, u64 place)
{
    auto one = [&](Player& who, bool viaParty)
    {
        if (!who.quests.log.visit(m_content.quests, target, place, viaParty)) return;
        who.quests.dirty = true;
        saveCharacter(who);
    };
    one(p, false);
    if (p.party)
        for (Player* m : partyMembersNear(p, kQuestPartyRange)) one(*m, true);
}

void GameServer::questKill(const std::vector<Player*>& fought, const std::vector<Player*>& party, Player* killer, const CreatureDef& def)
{
    for (Player* p : fought) questProgressOne(*p, ObjectiveKind::Kill, def.id, 1, false);
    for (Player* p : party) questProgressOne(*p, ObjectiveKind::Kill, def.id, 1, true);
    if (!killer) return;
    // A mob with a quest attached offers it to whoever killed it.
    bool any = false;
    for (const QuestDef* q : m_content.quests.givenBy(QuestSourceKind::Creature, def.id))
        any |= killer->quests.log.offerBlocker(*q, killer->level).empty() && standingBlocker(*killer, q->requiresFaction, q->requiresTier).empty();
    if (!any) return;
    auto& o = killer->quests.offer;
    o = {};
    o.source = QuestSourceKind::Creature;
    o.id = def.id;
    o.at = m_now;
    o.open = true;
    sendQuestOffer(*killer, def.name, false);
}

void GameServer::questVisits(Player& p)
{
    if (p.realm != kOverworld || !m_generator) return;
    const QuestDatabase& qdb = m_content.quests;
    // Any visit objective still short, the player's own or (shared) a party member's nearby?
    auto wants = [&](const Player& who, bool viaParty)
    {
        for (const auto& a : who.quests.log.active)
            if (const QuestDef* q = qdb.find(a.id))
                for (size_t i = 0; i < q->objectives.size() && i < a.progress.size(); ++i)
                    if (const QuestObjective& o = q->objectives[i]; o.kind == ObjectiveKind::Visit && a.progress[i] < o.count && (!viaParty || o.party)) return true;
        return false;
    };
    bool wanted = wants(p, false);
    if (!wanted && p.party)
        for (const Player* m : partyMembersNear(p, kQuestPartyRange)) wanted |= wants(*m, true);
    if (!wanted) return;
    const glm::vec3 at = p.sim.state.position;
    const i32 x = floorToInt(at.x), z = floorToInt(at.z);
    const StampPlacer& placer = m_generator->placer();
    // Inside a POI's or town part's footprint (any height: a tower's top or a crypt's stair counts).
    for (const auto& ps : placer.placementsTouching(x, z, x, z))
        if (ps.stamp && ps.distanceToFootprint(at.x, at.z) <= 0.0f) questVisit(p, ps.stamp->meta.id, ps.poiKey());
    // Inside a town's square.
    if (placer.towns().enabled())
        for (const auto& plan : placer.towns().plansTouching(x, z, x, z))
            if (plan && plan->site.def && x >= plan->site.minX() && x <= plan->site.maxX() && z >= plan->site.minZ() && z <= plan->site.maxZ())
                questVisit(p, plan->site.def->id, (static_cast<u64>(static_cast<u32>(plan->site.regionX)) << 32) | static_cast<u32>(plan->site.regionZ));
}

void GameServer::questFailed(Player& p, const std::string& id, const std::string& why)
{
    const QuestDef* q = m_content.quests.find(id);
    message(p, "Quest failed: " + (q ? q->name : id) + (why.empty() ? std::string() : " (" + why + ")"));
    m_events.emit(GameEvent::OnQuestFailed, {{"player", static_cast<double>(p.id)}, {"quest", id}, {"why", why}});
    BQ_LOG_INFO("server", "{} failed quest {} ({})", p.name, id, why);
    p.quests.dirty = true;
    saveCharacter(p, true);
}

void GameServer::acceptQuest(Player& p, const QuestDef& q)
{
    p.quests.log.accept(q);
    if (const auto it = std::find_if(p.quests.log.active.begin(), p.quests.log.active.end(),
            [&](const ActiveQuest& aq) { return aq.id == q.id; });
        it != p.quests.log.active.end() && p.quests.offer.open)
    {
        const auto& o = p.quests.offer;
        if (o.source == QuestSourceKind::Npc)
        {
            if (const Combatant* c = combatantOf(o.entity))
            {
                it->hasGiverPos = true;
                it->giverX = c->position.x;
                it->giverZ = c->position.z;
            }
        }
        else if (o.source == QuestSourceKind::Block)
        {
            it->hasGiverPos = true;
            it->giverX = static_cast<float>(o.cell.x) + 0.5f;
            it->giverZ = static_cast<float>(o.cell.z) + 0.5f;
        }
    }
    p.quests.dirty = true;
    p.quests.visitAt = 0.0; // standing in the place already counts at once
    saveCharacter(p, true);
    m_events.emit(GameEvent::OnQuestAccepted, {{"player", static_cast<double>(p.id)}, {"quest", q.id}});
}

std::string GameServer::completeQuest(Player& p, const QuestDef& q, bool takeItems, size_t choice)
{
    // Stage 11: the fixed rewards plus the choose_one option picked.
    QuestReward reward = q.reward;
    reward.chooseOne.clear();
    if (!q.reward.chooseOne.empty())
    {
        const QuestReward& picked = q.reward.chooseOne[std::min(choice, q.reward.chooseOne.size() - 1)];
        reward.items.insert(reward.items.end(), picked.items.begin(), picked.items.end());
        reward.gear.insert(reward.gear.end(), picked.gear.begin(), picked.gear.end());
    }
    const ItemDatabase& db = m_content.items;
    // Collect objectives hand their items over; rewards must fit in what's left.
    Inventory bag = p.inv;
    for (const auto& o : q.objectives)
        if (takeItems && o.kind == ObjectiveKind::Collect && !bag.take(o.target, {}, o.count)) return "You no longer have everything they asked for";
    for (const auto& it : reward.items)
        if (bag.add(it, db) > 0) return "Make room in your bag first";
    u64 uid = m_nextGearUid; // numbered only once it's given
    for (GearInstance g : reward.gear)
    {
        g.uid = uid++;
        if (!bag.addGear(std::move(g))) return "Make room in your bag first";
    }
    m_nextGearUid = uid;
    p.inv = std::move(bag);
    if (reward.gold > 0) giveGold(p, reward.gold, "quests");
    if (reward.xp > 0) grantXp(p, reward.xp);
    for (const auto& [faction, delta] : reward.reputation) changeStanding(p, faction, delta, true); // Stage 11
    p.quests.log.complete(q);
    if (q.bounty) p.quests.log.markContract(q.id, bountyRotation()); // Stage 11: once a rotation
    p.quests.dirty = true;
    saveCharacter(p, true);
    const std::string got = rewardText(reward, db);
    message(p, "Quest complete: " + q.name + (got.empty() ? std::string() : " (" + got + ")"));
    m_events.emit(GameEvent::OnQuestCompleted, {{"player", static_cast<double>(p.id)}, {"quest", q.id}});
    achieve(p, "quest", q.id, q.bounty ? std::vector<std::string>{"bounty"} : std::vector<std::string>{});
    BQ_LOG_INFO("server", "{} completed quest {}", p.name, q.id);
    return {};
}

// ---- actions ----------------------------------------------------------------------------------

std::optional<net::ActionResult> GameServer::useQuestBlock(Player& p, const net::PlayerAction& a)
{
    const QuestDatabase& qdb = m_content.quests;
    if (qdb.empty()) return std::nullopt;
    const glm::ivec3 cell{a.intAt(0), a.intAt(1), a.intAt(2)};
    Realm& realm = realmOf(p);
    const Voxel v = realm.world->voxelAt(cell.x, cell.y, cell.z);
    if (v.isEmpty()) return std::nullopt;
    const BlockDef& def = m_content.blockRegistry.def(v.material());
    if (!qdb.blockMatters(def.name)) return std::nullopt;
    if (!inReach(p, cell)) return fail(a, "Too far away");
    questProgress(p, ObjectiveKind::Use, def.name, 1);
    auto& o = p.quests.offer;
    o = {};
    o.source = QuestSourceKind::Block;
    o.cell = cell;
    o.id = def.name;
    o.at = m_now;
    o.open = true;
    if (sendQuestOffer(p, prettyId(def.name), false)) return done(a);
    o.open = false;
    if (def.loot) return std::nullopt; // a chest that's also a quest block: open it as usual
    if (!postedContracts(def.name, cell).empty()) return done(a, "Nothing on the board for you now. New contracts are posted every day");
    return done(a);
}

net::ActionResult GameServer::talkServices(Player& p, const net::PlayerAction& a, net::NetId id)
{
    const Creature* cr = m_reg.try_get<Creature>(entityOf(id));
    if (!cr || !cr->def) return fail(a, "Nobody to talk to");
    const auto vit = m_vendors.find(id);
    const VendorDef* vendor = vit != m_vendors.end() ? m_content.items.vendor(vit->second.vendor) : nullptr;
    auto& offer = p.quests.offer;
    offer = {};
    offer.source = QuestSourceKind::Npc;
    offer.entity = id;
    offer.id = cr->def->id;
    offer.org = cr->def->org; // Stage 11: any on-duty member serves its organization's quests
    offer.at = m_now;
    offer.open = true;
    if (sendQuestOffer(p, vendor ? vendor->name : cr->def->name, vendor != nullptr, cr->def->binds, cr->def->caravan, cr->def->heals, cr->def->artificer)) return done(a);
    offer.open = false;
    if (vendor)
    {
        net::PlayerAction open = a;
        open.kind = net::ActionKind::VendorOpen;
        open.ints = {static_cast<i32>(id)};
        return runEconomyAction(p, open);
    }
    return done(a, cr->def->name + " has nothing for you right now");
}

net::ActionResult GameServer::runQuestAction(Player& p, const net::PlayerAction& a)
{
    const QuestDatabase& qdb = m_content.quests;
    auto& offer = p.quests.offer;
    switch (a.kind)
    {
        case net::ActionKind::Talk:
        {
            const auto id = static_cast<net::NetId>(a.intAt(0));
            const entt::entity e = entityOf(id);
            const Combatant* c = e != entt::null && m_reg.valid(e) ? m_reg.try_get<Combatant>(e) : nullptr;
            const Creature* cr = c ? m_reg.try_get<Creature>(e) : nullptr;
            if (!cr || !cr->def || !cr->def->npc) return fail(a, "Nobody to talk to");
            if (c->realm != p.realm || glm::length(c->position - p.sim.state.position) > kTalkRange) return fail(a, "Too far away");
            questProgress(p, ObjectiveKind::Talk, cr->def->id, 1);
            m_events.emit(GameEvent::OnNpcInteracted, {{"player", static_cast<double>(p.id)}, {"npc", cr->def->id}});
            if (p.dialogue.open) closeDialogue(p);
            if (openDialogue(p, id, *cr->def)) return done(a); // Stage 11: an npc with a dialogue talks first
            return talkServices(p, a, id);
        }
        case net::ActionKind::UseItem:
        {
            const int slot = a.intAt(0, -1);
            const auto* st = Inventory::isBag(slot) ? std::get_if<ItemStack>(&p.inv.at(slot)) : nullptr;
            if (!st) return fail(a, "Nothing to use");
            if (qdb.givenBy(QuestSourceKind::Item, st->item).empty()) return fail(a, "You can't use that");
            offer = {};
            offer.source = QuestSourceKind::Item;
            offer.slot = slot;
            offer.id = st->item;
            offer.at = m_now;
            offer.open = true;
            if (sendQuestOffer(p, m_content.items.displayName(st->item), false)) return done(a);
            offer.open = false;
            return done(a, "There's nothing more to learn from it");
        }
        case net::ActionKind::QuestAccept:
        {
            const QuestDef* q = qdb.find(a.strAt(0));
            if (!q) return fail(a, "Unknown quest");
            if (!questOfferInRange(p) || !q->giver.reachedBy(offer.source, offer.id, offer.org)) return fail(a, "They're not offering that");
            if (const std::string why = p.quests.log.offerBlocker(*q, p.level); !why.empty()) return fail(a, why);
            if (const std::string why = standingBlocker(p, q->requiresFaction, q->requiresTier); !why.empty()) return fail(a, why);
            if (const std::string why = contractBlocker(p, *q); !why.empty()) return fail(a, why); // Stage 11 bounty boards
            acceptQuest(p, *q);
            return done(a, "Quest accepted: " + q->name);
        }
        case net::ActionKind::QuestComplete:
        {
            const QuestDef* q = qdb.find(a.strAt(0));
            const ActiveQuest* active = q ? p.quests.log.find(q->id) : nullptr;
            if (!active) return fail(a, "You're not on that quest");
            if (!q->turnIn) return fail(a, "It completes by itself");
            if (!questOfferInRange(p) || !q->turnIn->reachedBy(offer.source, offer.id, offer.org)) return fail(a, "Hand it in where you were told to");
            if (!matchesTurnIn(p, *q, *active)) return fail(a, "Return to the one who gave you this quest");
            if (!p.quests.log.objectivesMet(*q, *active, &p.inv)) return fail(a, "It isn't finished yet");
            const int choice = a.intAt(0, -1); // Stage 11: choose_one
            if (!q->reward.chooseOne.empty() && (choice < 0 || choice >= static_cast<int>(q->reward.chooseOne.size()))) return fail(a, "Choose a reward first");
            if (const std::string why = completeQuest(p, *q, true, static_cast<size_t>(std::max(choice, 0))); !why.empty()) return fail(a, why);
            return done(a);
        }
        case net::ActionKind::QuestAbandon:
        {
            const QuestDef* q = qdb.find(a.strAt(0));
            if (!q || !p.quests.log.abandon(q->id)) return fail(a, "You're not on that quest");
            p.quests.dirty = true;
            saveCharacter(p, true);
            return done(a, "Quest abandoned: " + q->name);
        }
        default: break;
    }
    return fail(a, "unknown action");
}

// ---- every tick -------------------------------------------------------------------------------

void GameServer::tickQuests(double now)
{
    const QuestDatabase& qdb = m_content.quests;
    for (auto& [_, p] : m_players)
    {
        auto& qs = p.quests;
        if (qdb.anyVisits() && now >= qs.visitAt)
        {
            qs.visitAt = now + kVisitEvery;
            questVisits(p);
        }
        // Quests with nowhere to hand them in complete as soon as their objectives are met.
        std::vector<const QuestDef*> ready;
        for (const auto& a : qs.log.active)
            if (const QuestDef* q = qdb.find(a.id); q && !q->turnIn && qs.log.objectivesMet(*q, a, &p.inv)) ready.push_back(q);
        for (const QuestDef* q : ready)
            if (const std::string why = completeQuest(p, *q); !why.empty() && now >= qs.bagWarnAt)
            {
                message(p, q->name + ": " + why);
                qs.bagWarnAt = now + kBagWarnSeconds;
            }
        if (qs.offer.open && !questOfferInRange(p))
        {
            qs.offer.open = false;
            m_host.send(p.clientId, net::Channel::Control, net::encode(net::QuestOffer{}), true); // closes the dialog
        }
        if (p.dialogue.open && !dialogueInRange(p)) closeDialogue(p); // Stage 11: walked away, or the npc is gone
        tickRumors(p, now);
        // Stage 11: timed quests' clocks run each second the player is here.
        if (qs.clockAt == 0.0 || now < qs.clockAt - 2.0) qs.clockAt = now + 1.0;
        else if (now >= qs.clockAt)
        {
            qs.clockAt += 1.0;
            for (const std::string& id : qs.log.runClock(1)) questFailed(p, id, "out of time");
        }
        if (qs.dirty)
        {
            qs.dirty = false;
            net::QuestLogState m;
            for (const auto& a : qs.log.active)
            {
                net::QuestLogState::Active e{a.id, {}, a.timeLeft, a.hasGiverPos, a.giverX, a.giverZ};
                for (u32 v : a.progress) e.progress.push_back(static_cast<u16>(std::min<u32>(v, 0xFFFF)));
                m.active.push_back(std::move(e));
            }
            m.done = qs.log.done;
            m.heard = qs.log.heard; // Stage 11: rumors (leads in the log)
            m_host.send(p.clientId, net::Channel::Control, net::encode(m), true);
        }
    }
}

// ---- scripting --------------------------------------------------------------------------------

void GameServer::bindQuestApi()
{
    sol::state& lua = m_scripts->lua();
    sol::table bq = lua["bq"];
    sol::table quests = lua.create_table();
    bq["quests"] = quests;
    // Every function takes a player's entity id (as events give it) and a quest id. An unknown
    // quest is an error (a typo); an unknown player is not (they may have left).
    auto questOf = [this](const char* fn, const std::string& id) -> const QuestDef&
    {
        const QuestDef* q = m_content.quests.find(id);
        if (!q) throw sol::error(std::string("bq.quests.") + fn + ": unknown quest '" + id + "'");
        return *q;
    };
    auto playerOf = [this](double id)
    { return playerByEntity(static_cast<net::NetId>(id)); };

    // bq.quests.give(player, quest) -> true | false, why. Skips the level and `requires` (the script
    // decides); not if it's in the log, done (and not repeatable) or the log is full.
    quests.set_function("give", [this, questOf, playerOf](double id, const std::string& quest) -> std::tuple<bool, std::string>
    {
        const QuestDef& q = questOf("give", quest);
        Player* p = playerOf(id);
        if (!p) return {false, "no such player"};
        auto& log = p->quests.log;
        if (log.find(q.id)) return {false, "already on it"};
        if (!q.repeatable && log.isDone(q.id)) return {false, "already done"};
        if (log.active.size() >= QuestLog::kMaxActive) return {false, "quest log full"};
        acceptQuest(*p, q);
        message(*p, "Quest accepted: " + q.name);
        return {true, ""};
    });
    // bq.quests.complete(player, quest [, choice]) -> true | false, why. Hands it in now wherever
    // the player is, whatever its objectives: gives the rewards, takes no collect items. `choice`:
    // which choose_one reward (1-based, default 1).
    quests.set_function("complete", [this, questOf, playerOf](double id, const std::string& quest, sol::optional<double> choice) -> std::tuple<bool, std::string>
    {
        const QuestDef& q = questOf("complete", quest);
        const double pick = choice.value_or(1.0);
        if (!q.reward.chooseOne.empty() && (pick < 1 || pick > static_cast<double>(q.reward.chooseOne.size())))
            throw sol::error("bq.quests.complete: '" + q.id + "' has rewards to choose 1.." + std::to_string(q.reward.chooseOne.size()));
        Player* p = playerOf(id);
        if (!p) return {false, "no such player"};
        if (!p->quests.log.find(q.id)) return {false, "not on it"};
        if (std::string why = completeQuest(*p, q, false, static_cast<size_t>(pick) - (q.reward.chooseOne.empty() ? 0 : 1)); !why.empty()) return {false, why};
        return {true, ""};
    });
    // bq.quests.fail(player, quest [, why]) -> true if it was in the log: it leaves the log undone,
    // with "Quest failed: Name (why)" and OnQuestFailed, as when a timed quest runs out.
    quests.set_function("fail", [this, questOf, playerOf](double id, const std::string& quest, sol::optional<std::string> why) -> bool
    {
        const QuestDef& q = questOf("fail", quest);
        Player* p = playerOf(id);
        if (!p || !p->quests.log.abandon(q.id)) return false;
        questFailed(*p, q.id, why.value_or("").substr(0, 80));
        return true;
    });
    // bq.quests.abandon(player, quest) -> true if it was in the log (its progress is forgotten).
    quests.set_function("abandon", [this, questOf, playerOf](double id, const std::string& quest) -> bool
    {
        const QuestDef& q = questOf("abandon", quest);
        Player* p = playerOf(id);
        if (!p || !p->quests.log.abandon(q.id)) return false;
        p->quests.dirty = true;
        saveCharacter(*p, true);
        return true;
    });
    // bq.quests.status(player, quest) -> "none", "active", "ready" (objectives met) or "done".
    quests.set_function("status", [questOf, playerOf](double id, const std::string& quest) -> std::string
    {
        const QuestDef& q = questOf("status", quest);
        Player* p = playerOf(id);
        if (!p) return "none";
        const auto& log = p->quests.log;
        if (const ActiveQuest* a = log.find(q.id)) return log.objectivesMet(q, *a, &p->inv) ? "ready" : "active";
        return log.isDone(q.id) ? "done" : "none";
    });
    // bq.quests.progress(player, quest) -> { count, ... } per objective (collect: the bag), or nil.
    quests.set_function("progress", [questOf, playerOf](sol::this_state s, double id, const std::string& quest) -> sol::object
    {
        sol::state_view L(s);
        const QuestDef& q = questOf("progress", quest);
        Player* p = playerOf(id);
        const ActiveQuest* a = p ? p->quests.log.find(q.id) : nullptr;
        if (!a) return sol::make_object(L, sol::lua_nil);
        sol::table t = L.create_table();
        for (size_t i = 0; i < q.objectives.size(); ++i) t[i + 1] = p->quests.log.count(q, *a, i, &p->inv);
        return t;
    });
    // bq.quests.setProgress(player, quest, objective (1-based), count) -> true if it changed. Any
    // kind but collect; clamped to the objective's count.
    quests.set_function("setProgress", [this, questOf, playerOf](double id, const std::string& quest, double objective, double value) -> bool
    {
        const QuestDef& q = questOf("setProgress", quest);
        if (objective < 1 || objective > static_cast<double>(q.objectives.size()))
            throw sol::error("bq.quests.setProgress: '" + q.id + "' has objectives 1.." + std::to_string(q.objectives.size()));
        Player* p = playerOf(id);
        if (!p || !p->quests.log.setProgress(q, static_cast<size_t>(objective) - 1, static_cast<u32>(std::clamp(value, 0.0, 999.0)))) return false;
        p->quests.dirty = true;
        saveCharacter(*p);
        return true;
    });
    // bq.quests.advance(player, key [, n]) -> true if any script objective with this key moved in
    // the player's log. The way scripts report their own objectives ({"script": key} in the quest
    // file); party members nearby get it too where the objective has "party": true.
    quests.set_function("advance", [this, playerOf](double id, const std::string& key, sol::optional<double> n) -> bool
    {
        const double by = n.value_or(1.0);
        if (by < 1 || by > 999) throw sol::error("bq.quests.advance: n must be 1..999");
        Player* p = playerOf(id);
        return p && questProgress(*p, ObjectiveKind::Script, key, static_cast<u32>(by)); // party: objectives that say so
    });
    // bq.quests.info(quest) -> { id, name, level, repeatable, time_limit, choices, chain, chapter,
    // objectives = { {kind, target, count, text}, ... } } or nil. time_limit: seconds (0 = none);
    // choices: how many choose_one rewards; chain and chapter only for a chapter of a chain.
    quests.set_function("info", [this](sol::this_state s, const std::string& quest) -> sol::object
    {
        sol::state_view L(s);
        const QuestDef* q = m_content.quests.find(quest);
        if (!q) return sol::make_object(L, sol::lua_nil);
        sol::table t = L.create_table();
        t["id"] = q->id;
        t["name"] = q->name;
        t["level"] = q->level;
        t["repeatable"] = q->repeatable;
        t["time_limit"] = q->timeLimit;              // Stage 11
        t["choices"] = q->reward.chooseOne.size();
        size_t chapter = 0;
        if (const QuestChain* c = m_content.quests.chainOf(q->id, &chapter))
        {
            t["chain"] = c->id;
            t["chapter"] = chapter;
        }
        sol::table objs = L.create_table();
        for (size_t i = 0; i < q->objectives.size(); ++i)
        {
            const QuestObjective& o = q->objectives[i];
            sol::table ot = L.create_table();
            ot["kind"] = nameOf(o.kind);
            ot["target"] = o.target;
            ot["count"] = o.count;
            ot["text"] = objectiveText(o, &m_content.items, &m_content.combat);
            objs[i + 1] = ot;
        }
        t["objectives"] = objs;
        return t;
    });
}

} // namespace bq::sim
