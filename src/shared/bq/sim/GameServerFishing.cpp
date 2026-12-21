// Stage 15 milestone 10: fishing (docs/SKILLS.md#fishing).
//   Cast    with a rod held, at water within reach: the bobber lands on the surface, and the biome
//           and the water's depth there pick the catch table. A bite comes 4-15 s later.
//   Hook    within the hook window (1 s) of the bite, or it gets away. Too soon scares it off.
//   Reel    pulling lands it in `pull_seconds` of pulling, but strains the line by the catch's
//           strength; easing off lets the strain go and the fish take back a little line. Strain 1
//           snaps the line. The catch is rolled when hooked, from what the angler's level allows.
//   Moving, being hit, putting the rod away, riding, swimming or dying brings the line in.
#include "bq/sim/GameServer.h"

#include "bq/items/Crafting.h"
#include "bq/worldgen/WorldGenerator.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <format>

namespace bq::sim
{

namespace
{

net::ActionResult fail(const net::PlayerAction& a, std::string msg) { return {a.requestId, false, std::move(msg)}; }
net::ActionResult done(const net::PlayerAction& a, std::string msg = {}) { return {a.requestId, true, std::move(msg)}; }

constexpr double kHookGrace = 0.25;  // the hook window's allowance for the round trip
constexpr double kReelSend = 0.1;    // FishingState while reeling, 10 a second
constexpr int kMaxDepth = 64;

} // namespace

net::FishPhase GameServer::fishingPhaseOf(net::NetId player) const
{
    for (const auto& [_, p] : m_players)
        if (p.id == player) return p.fishing.phase;
    return net::FishPhase::None;
}

std::string GameServer::fishBlocker(const Player& p) const
{
    const Combatant* me = combatantOf(p.id);
    if (!me || !me->alive()) return "You can't fish while dead";
    if (me->statuses.stunned()) return "You are stunned";
    if (equippedTool(p.inv, m_content.items) != "rod") return "Hold a fishing rod to fish";
    if (mountOf(p.id)) return "You can't fish while riding";
    if (p.sim.state.swimming()) return "You can't fish while swimming";
    if (p.sim.state.climbing) return "You can't fish while climbing";
    return {};
}

void GameServer::endFishing(Player& p, const std::string& why)
{
    if (p.fishing.phase == net::FishPhase::None) return;
    p.fishing = {};
    sendFishing(p, true);
    if (!why.empty()) message(p, why);
}

void GameServer::sendFishing(Player& p, bool now)
{
    const Fishing& f = p.fishing;
    net::FishingState s;
    s.phase = f.phase;
    s.bobber = f.bobber;
    s.tension = static_cast<f32>(f.tension);
    s.progress = static_cast<f32>(f.progress);
    s.pulling = f.pulling;
    if (f.phase == net::FishPhase::Bite) s.timeLeft = static_cast<f32>(std::max(0.0, f.at - m_now));
    else if (f.phase == net::FishPhase::Reeling) s.timeLeft = static_cast<f32>(std::max(0.0, f.at - m_now));
    if (!now && s == p.fishingSent) return;
    p.fishingSent = s;
    p.fishingSentAt = m_now;
    m_host.send(p.clientId, net::Channel::Control, net::encode(s), true);
}

net::ActionResult GameServer::runFishingAction(Player& p, const net::PlayerAction& a)
{
    const FishingDatabase& db = m_content.fishing;
    const FishingConfig& cfg = db.config();
    Fishing& f = p.fishing;
    switch (a.kind)
    {
        case net::ActionKind::FishCast:
        {
            if (db.empty()) return fail(a, "Nothing bites in this world");
            if (const std::string why = fishBlocker(p); !why.empty()) return fail(a, why);
            Realm& realm = realmOf(p);
            const BlockRegistry& blocks = m_content.blockRegistry;
            glm::ivec3 cell{a.intAt(0, 0), a.intAt(1, 0), a.intAt(2, 0)};
            if (!blocks.liquid(realm.world->voxelAt(cell.x, cell.y, cell.z))) return fail(a, "Cast at water");
            for (int i = 0; i < kMaxDepth && blocks.liquid(realm.world->voxelAt(cell.x, cell.y + 1, cell.z)); ++i) ++cell.y; // up to the surface
            const glm::vec3 eye = p.sim.state.position + glm::vec3(0.0f, m_simCfg.params.eyeHeight, 0.0f);
            const glm::vec3 surface{static_cast<float>(cell.x) + 0.5f, static_cast<float>(cell.y) + 0.875f, static_cast<float>(cell.z) + 0.5f};
            if (glm::length(surface - eye) > cfg.range + 1.0f) return fail(a, "That water is too far away");
            int depth = 0;
            while (depth < kMaxDepth && blocks.liquid(realm.world->voxelAt(cell.x, cell.y - depth, cell.z))) ++depth;
            const auto& biomes = m_generator->data().biomes;
            const int bi = m_generator->biomeAt(cell.x, cell.z);
            const std::string biome = bi >= 0 && static_cast<size_t>(bi) < biomes.size() ? biomes[static_cast<size_t>(bi)].name : std::string();
            const FishTable* table = p.realm == kOverworld ? db.table(biome, depth) : nullptr;
            if (!table) return fail(a, "Nothing bites here");
            f = {};
            f.phase = net::FishPhase::Waiting;
            f.table = table;
            f.bobber = surface;
            f.from = p.sim.state.position;
            if (const Combatant* me = combatantOf(p.id)) f.health = me->vitals.health;
            f.at = m_now + cfg.biteMin + (cfg.biteMax - cfg.biteMin) * static_cast<double>(rollCount(0, 1000)) / 1000.0;
            f.lastTick = m_now;
            breakHidden(p.id);
            sendFishing(p, true);
            return done(a);
        }
        case net::ActionKind::FishHook:
        {
            if (f.phase == net::FishPhase::Waiting)
            {
                endFishing(p, "Too soon: you scared it off");
                return fail(a, "Too soon");
            }
            if (f.phase != net::FishPhase::Bite) return fail(a, "Nothing is biting");
            if (m_now > f.at + kHookGrace)
            {
                endFishing(p, "Too late: it got away");
                return fail(a, "Too late");
            }
            // What's on the line: from what this angler's level can catch, by weight.
            const int level = p.skills.set.level(m_content.skills, "fishing");
            std::vector<const FishCatch*> can;
            u32 total = 0;
            for (const auto& c : f.table->catches)
                if (c.skill <= level)
                {
                    can.push_back(&c);
                    total += c.weight;
                }
            if (can.empty()) // (the checks make sure a level 1 angler can catch something)
            {
                endFishing(p, "It got away");
                return fail(a, "It got away");
            }
            u32 roll = rollCount(1, total);
            for (const FishCatch* c : can)
            {
                f.catchOn = c;
                if (roll <= c->weight) break;
                roll -= c->weight;
            }
            f.phase = net::FishPhase::Reeling;
            f.at = m_now + cfg.reelTimeout;
            f.tension = f.progress = 0.0;
            f.pulling = false;
            sendFishing(p, true);
            return done(a, "Hooked! Pull, and ease off when the line strains");
        }
        case net::ActionKind::FishReel:
            if (f.phase != net::FishPhase::Reeling) return fail(a, "Nothing on the line");
            f.pulling = a.intAt(0, 0) != 0;
            return done(a);
        case net::ActionKind::FishStop:
            if (f.phase == net::FishPhase::None) return fail(a, "You aren't fishing");
            endFishing(p, f.phase == net::FishPhase::Reeling ? "You let it go" : "You reel in your line");
            return done(a);
        default: break;
    }
    return fail(a, "Bad fishing action");
}

void GameServer::landFish(Player& p)
{
    const FishCatch c = *p.fishing.catchOn;
    const std::string table = p.fishing.table->id;
    p.fishing = {};
    sendFishing(p, true);
    std::string what;
    if (!c.item.empty())
    {
        const StackItemDef* d = m_content.items.item(c.item);
        what = d ? d->name : c.item;
        if (p.inv.add({c.item, {}, 1}, m_content.items) > 0)
        {
            message(p, std::format("You land {}, but your bag is full: you let it go", what));
            return;
        }
        message(p, std::format("You caught {}!", what));
    }
    if (c.rumor) readBottle(p);
    awardSkill(p, "fishing", c.xp, c.skill);
    m_events.emit(GameEvent::OnFishCaught, {{"player", static_cast<double>(p.id)}, {"item", c.item}, {"rare", c.rare ? 1.0 : 0.0}, {"table", table}});
    if (!c.item.empty()) achieve(p, "fish", c.item, c.rare ? std::vector<std::string>{"rare"} : std::vector<std::string>{});
}

void GameServer::readBottle(Player& p)
{
    const RumorDatabase& db = m_content.rumors;
    const auto can = db.empty() ? std::vector<const RumorDef*>{} : db.hearable(dialogueContext(p), 0xFF, p.quests.log.heard);
    if (can.empty() || p.quests.log.heard.size() >= kMaxRumorsHeard)
    {
        message(p, "You fish out a bottle. The note inside is too faded to read.");
        return;
    }
    const RumorDef& r = *can[rollCount(0, static_cast<u32>(can.size()) - 1)];
    p.quests.log.hear(r.id);
    p.quests.dirty = true;
    saveCharacter(p);
    message(p, std::format("You fish out a bottle. The note inside reads: \"{}\"", dialogueText(r.text, p.name)));
    if (!r.leadText.empty()) message(p, "New lead: " + r.leadText + " (quest log, J)");
    m_events.emit(GameEvent::OnRumorHeard, {{"player", static_cast<double>(p.id)}, {"rumor", r.id}});
}

void GameServer::tickFishing(double now)
{
    const FishingConfig& cfg = m_content.fishing.config();
    for (auto& [_, p] : m_players)
    {
        Fishing& f = p.fishing;
        if (f.phase == net::FishPhase::None) continue;
        const double dt = std::clamp(now - f.lastTick, 0.0, 0.5);
        f.lastTick = now;
        const Combatant* me = combatantOf(p.id);
        std::string stop = fishBlocker(p);
        if (stop.empty() && glm::length(p.sim.state.position - f.from) > cfg.moveTolerance) stop = "You moved: your line comes in";
        if (stop.empty() && me && me->vitals.health < f.health) stop = "You were hit: your line comes in";
        if (!stop.empty())
        {
            endFishing(p, stop);
            continue;
        }
        if (me) f.health = me->vitals.health; // regen raises the mark; only a drop is a blow
        switch (f.phase)
        {
            case net::FishPhase::Waiting:
                if (now >= f.at)
                {
                    f.phase = net::FishPhase::Bite;
                    f.at = now + cfg.hookWindow;
                    sendFishing(p, true);
                }
                break;
            case net::FishPhase::Bite:
                if (now > f.at + kHookGrace) endFishing(p, "Too late: it got away");
                break;
            case net::FishPhase::Reeling:
                if (f.pulling)
                {
                    f.progress += dt / cfg.pullSeconds;
                    f.tension += dt * cfg.strainRate * f.catchOn->strength;
                }
                else
                {
                    f.tension = std::max(0.0, f.tension - dt * cfg.easeRate);
                    f.progress = std::max(0.0, f.progress - dt * cfg.slipRate);
                }
                if (f.tension >= 1.0) endFishing(p, "The line snapped!");
                else if (f.progress >= 1.0) landFish(p);
                else if (now > f.at) endFishing(p, "It got away");
                else if (now - p.fishingSentAt >= kReelSend) sendFishing(p, false);
                break;
            case net::FishPhase::None: break;
        }
    }
}

} // namespace bq::sim
