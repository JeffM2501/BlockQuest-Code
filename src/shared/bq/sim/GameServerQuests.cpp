// GameServer: quests (docs/QUESTS.md). The log lives on the player and is saved with the
// character; the client is told the whole log whenever it changes (QuestLogState) and gets a
// dialog (QuestOffer) when it talks to an NPC, uses a block, reads an item or kills a mob that
// has quests. Accepting and handing in only work from the dialog that was sent, while its giver
// is still in reach.
#include "bq/sim/GameServer.h"

#include "bq/core/Log.h"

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

net::ActionResult fail(const net::PlayerAction& a, std::string msg) { return {a.requestId, false, std::move(msg)}; }
net::ActionResult done(const net::PlayerAction& a, std::string msg = {}) { return {a.requestId, true, std::move(msg)}; }

// "notice_board" -> "Notice board"
std::string blockTitle(std::string_view id)
{
    std::string s(id);
    for (char& c : s)
        if (c == '_') c = ' ';
    if (!s.empty()) s[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(s[0])));
    return s;
}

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
    }
    return false;
}

bool GameServer::sendQuestOffer(Player& p, const std::string& speaker, bool shop)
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
    auto add = [&](const QuestDef& q, net::QuestOfferState s)
    {
        for (const auto& e : m.entries)
            if (e.quest == q.id) return;
        m.entries.push_back({q.id, s});
    };
    // Hand-ins first, then what's on offer, then reminders of quests this giver set you on.
    const bool canTurnIn = o.source == QuestSourceKind::Npc || o.source == QuestSourceKind::Block;
    if (canTurnIn)
        for (const QuestDef* q : db.turnedInAt(o.source, o.id))
            if (const ActiveQuest* a = log.find(q->id); a && log.objectivesMet(*q, *a, &p.inv)) add(*q, net::QuestOfferState::TurnIn);
    for (const QuestDef* q : db.givenBy(o.source, o.id))
        if (log.offerBlocker(*q, p.level).empty()) add(*q, net::QuestOfferState::Offer);
    if (o.source != QuestSourceKind::Creature)
    {
        if (canTurnIn)
            for (const QuestDef* q : db.turnedInAt(o.source, o.id))
                if (log.find(q->id)) add(*q, net::QuestOfferState::InProgress);
        for (const QuestDef* q : db.givenBy(o.source, o.id))
            if (log.find(q->id)) add(*q, net::QuestOfferState::InProgress);
    }
    if (m.entries.empty()) return false;
    m_host.send(p.clientId, net::Channel::Control, net::encode(m), true);
    return true;
}

// ---- progress ---------------------------------------------------------------------------------

void GameServer::questProgress(Player& p, ObjectiveKind kind, const std::string& target, u32 n)
{
    if (n == 0 || p.quests.log.active.empty()) return;
    if (p.quests.log.progress(m_content.quests, kind, target, n))
    {
        p.quests.dirty = true;
        saveCharacter(p);
    }
}

void GameServer::questKill(const std::vector<Player*>& earners, Player* killer, const CreatureDef& def)
{
    for (Player* p : earners) questProgress(*p, ObjectiveKind::Kill, def.id, 1);
    if (!killer) return;
    // A mob with a quest attached offers it to whoever killed it.
    bool any = false;
    for (const QuestDef* q : m_content.quests.givenBy(QuestSourceKind::Creature, def.id))
        any |= killer->quests.log.offerBlocker(*q, killer->level).empty();
    if (!any) return;
    auto& o = killer->quests.offer;
    o = {};
    o.source = QuestSourceKind::Creature;
    o.id = def.id;
    o.at = m_now;
    o.open = true;
    sendQuestOffer(*killer, def.name, false);
}

std::string GameServer::completeQuest(Player& p, const QuestDef& q)
{
    const ItemDatabase& db = m_content.items;
    // Collect objectives hand their items over; rewards must fit in what's left.
    Inventory bag = p.inv;
    for (const auto& o : q.objectives)
        if (o.kind == ObjectiveKind::Collect && !bag.take(o.target, {}, o.count)) return "You no longer have everything they asked for";
    for (const auto& it : q.reward.items)
        if (bag.add(it, db) > 0) return "Make room in your bag first";
    p.inv = std::move(bag);
    if (q.reward.gold > 0) giveGold(p, q.reward.gold);
    if (q.reward.xp > 0) grantXp(p, q.reward.xp);
    p.quests.log.complete(q);
    p.quests.dirty = true;
    saveCharacter(p, true);
    std::string got;
    auto add = [&](const std::string& s)
    { got += (got.empty() ? "" : ", ") + s; };
    if (q.reward.xp) add(std::to_string(q.reward.xp) + " XP");
    if (q.reward.gold) add(std::to_string(q.reward.gold) + " gold");
    for (const auto& it : q.reward.items) add(std::to_string(it.count) + " x " + db.displayName(it.item, it.variant));
    message(p, "Quest complete: " + q.name + (got.empty() ? std::string() : " (" + got + ")"));
    m_events.emit(GameEvent::OnQuestCompleted, {{"player", static_cast<double>(p.id)}, {"quest", q.id}});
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
    if (sendQuestOffer(p, blockTitle(def.name), false)) return done(a);
    o.open = false;
    if (def.loot) return std::nullopt; // a chest that's also a quest block: open it as usual
    return done(a);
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
            const auto vit = m_vendors.find(id);
            const VendorDef* vendor = vit != m_vendors.end() ? m_content.items.vendor(vit->second.vendor) : nullptr;
            offer = {};
            offer.source = QuestSourceKind::Npc;
            offer.entity = id;
            offer.id = cr->def->id;
            offer.at = m_now;
            offer.open = true;
            m_events.emit(GameEvent::OnNpcInteracted, {{"player", static_cast<double>(p.id)}, {"npc", cr->def->id}});
            if (sendQuestOffer(p, vendor ? vendor->name : cr->def->name, vendor != nullptr)) return done(a);
            offer.open = false;
            if (vendor)
            {
                net::PlayerAction open = a;
                open.kind = net::ActionKind::VendorOpen;
                return runEconomyAction(p, open);
            }
            return done(a, cr->def->name + " has nothing for you right now");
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
            if (!questOfferInRange(p) || !q->giver.is(offer.source, offer.id)) return fail(a, "They're not offering that");
            if (const std::string why = p.quests.log.offerBlocker(*q, p.level); !why.empty()) return fail(a, why);
            p.quests.log.accept(*q);
            p.quests.dirty = true;
            saveCharacter(p, true);
            m_events.emit(GameEvent::OnQuestAccepted, {{"player", static_cast<double>(p.id)}, {"quest", q->id}});
            return done(a, "Quest accepted: " + q->name);
        }
        case net::ActionKind::QuestComplete:
        {
            const QuestDef* q = qdb.find(a.strAt(0));
            const ActiveQuest* active = q ? p.quests.log.find(q->id) : nullptr;
            if (!active) return fail(a, "You're not on that quest");
            if (!q->turnIn) return fail(a, "It completes by itself");
            if (!questOfferInRange(p) || !q->turnIn->is(offer.source, offer.id)) return fail(a, "Hand it in where you were told to");
            if (!p.quests.log.objectivesMet(*q, *active, &p.inv)) return fail(a, "It isn't finished yet");
            if (const std::string why = completeQuest(p, *q); !why.empty()) return fail(a, why);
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
        if (qs.dirty)
        {
            qs.dirty = false;
            net::QuestLogState m;
            for (const auto& a : qs.log.active)
            {
                net::QuestLogState::Active e{a.id, {}};
                for (u32 v : a.progress) e.progress.push_back(static_cast<u16>(std::min<u32>(v, 0xFFFF)));
                m.active.push_back(std::move(e));
            }
            m.done = qs.log.done;
            m_host.send(p.clientId, net::Channel::Control, net::encode(m), true);
        }
    }
}

} // namespace bq::sim
