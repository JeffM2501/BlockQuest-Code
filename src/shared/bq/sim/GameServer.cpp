#include "bq/sim/GameServer.h"

#include "bq/sim/AuditDetail.h"
#include "bq/core/Clock.h"
#include "bq/core/Hash.h"
#include "bq/core/FrameWatch.h"
#include "bq/core/Log.h"
#include "bq/persist/IoThread.h"
#include "bq/script/ScriptHost.h"

#include <algorithm>
#include <chrono>
#include <utility>
#include <cmath>

namespace bq::sim
{

u32 playerColorFor(std::string_view name)
{
    // Bright, distinct colours from the name (hue from the hash).
    const float h = static_cast<float>(fnv1a64(name) % 360u) / 60.0f;
    const float s = 0.65f, v = 0.95f;
    const float c = v * s, x = c * (1.0f - std::abs(std::fmod(h, 2.0f) - 1.0f)), m = v - c;
    float r = 0, g = 0, b = 0;
    if (h < 1)
    {
        r = c;
        g = x;
    }
    else if (h < 2)
    {
        r = x;
        g = c;
    }
    else if (h < 3)
    {
        g = c;
        b = x;
    }
    else if (h < 4)
    {
        g = x;
        b = c;
    }
    else if (h < 5)
    {
        r = x;
        b = c;
    }
    else
    {
        r = c;
        b = x;
    }
    auto to8 = [&](float f)
    { return static_cast<u32>(std::lround((f + m) * 255.0f)) & 0xFFu; };
    return (to8(r) << 24) | (to8(g) << 16) | (to8(b) << 8) | 0xFFu;
}

namespace
{

ColumnCoord columnOf(const glm::vec3& p)
{
    return {floorDiv(floorToInt(p.x), kChunkSize), floorDiv(floorToInt(p.z), kChunkSize)};
}

} // namespace

GameServer::GameServer(const GameContent& content, u64 seed, JobSystem& jobs, GameServerConfig cfg)
    : m_content(content), m_cfg(std::move(cfg)), m_jobs(jobs)
{
    m_generator = std::make_unique<WorldGenerator>(seed, content.worldgen, content.blockRegistry, content.stamps);
    addRealm(kOverworld, *m_generator, nullptr, {});
    const auto& n = content.config.network;
    m_repl.aoiRadius = n.aoiRadius;
    m_repl.budgetBytes = n.snapshotBudgetBytes;
    m_simCfg.tickSeconds = 1.0f / static_cast<float>(std::max(1u, m_cfg.host.tickRate));
    m_simCfg.allowFly = m_cfg.allowFly;
    m_noAggro = m_cfg.noAggro;
    m_cfg.host.worldSeed = seed;

    m_host.onPrepareWelcome = [this](const net::ConnectedClient& c, net::ServerWelcome& w)
    { onJoin(c, w); };
    m_host.onClientJoined = [this](const net::ConnectedClient& c)
    { onJoined(c); };
    m_host.onClientLeft = [this](const net::ConnectedClient& c, net::DisconnectReason)
    { onLeft(c); };
    m_host.onValidateHello = [this](const net::ConnectedClient& c)
    { return validateHello(c); };
    m_host.onHoldHello = [this](const net::ConnectedClient& c)
    { return holdForLogin(c); };
    m_rngState = seed ^ 0xC0FFEE5EEDull;
    m_clockHour = DayClock::wrap(m_cfg.startHour >= 0.0 ? m_cfg.startHour : content.config.day.startHour);
    loadNameRules();
    m_badLogins = net::RateWindow(m_cfg.badLogins, m_cfg.loginBlockSeconds);
    openDatabase();
    loadWorld();
    initGameplay();
}

GameServer::~GameServer() { shutdown(); }

GameServer::Realm& GameServer::addRealm(u32 id, const ColumnSource& source, std::unique_ptr<ColumnSource> owned, std::string dungeonId)
{
    auto r = std::make_unique<Realm>();
    r->id = id;
    r->dungeonId = std::move(dungeonId);
    r->seed = source.seed();
    r->ownedSource = std::move(owned);
    r->source = &source;
    r->world = std::make_unique<ServerWorld>(source, m_jobs);
    const auto& n = m_content.config.network;
    StreamConfig sc;
    sc.radiusMax = n.streamRadiusMax;
    sc.simRadius = n.simRadius;
    sc.budgetBytesPerTick = n.streamBudgetBytes;
    sc.auditInterval = n.auditIntervalSeconds;
    sc.streamFull = m_cfg.streamFull;
    r->streamer = std::make_unique<ChunkStreamer>(*r->world, sc);
    r->navSource = std::make_unique<ServerNavSource>(*r->world);
    r->nav = std::make_unique<nav::NavGrid>(*r->navSource, m_content.blockRegistry);
    r->water = std::make_unique<WaterFlow>(m_content.blockRegistry);
    Realm& out = *r;
    m_realms[id] = std::move(r);
    return out;
}

u32 GameServer::realmOfEntity(net::NetId id) const
{
    if (auto it = m_combatIds.find(id); it != m_combatIds.end())
        if (const Combatant* c = m_reg.try_get<Combatant>(it->second)) return c->realm;
    return kOverworld;
}

bool GameServer::start()
{
    // Milestone 13: the dev vendors stand before anyone connects. Placing them plans the roads
    // around spawn (seconds), which on the first tick held up the first logins past their timeout.
    placeDevVendors();
    findStart(); // Stage 17: likewise
    findAllWorldBossPlaces();
    planDebugSpawns();
    if (m_cfg.marketSeed > 0) // Stage 13 milestone 13 (--market-load): a large market to search, topped up to the seed
    {
        const auto held = std::count_if(m_listings.begin(), m_listings.end(), [](const auto& l)
        { return l.second.seller == "#load_sellers"; });
        if (held < m_cfg.marketSeed) debugSeedMarket(m_cfg.marketSeed - static_cast<int>(held));
    }
    return m_host.start(m_cfg.host);
}

void GameServer::shutdown()
{
    m_closing = true;
    tickLeaving(m_now); // Stage 17: those who stayed after leaving in a fight are saved and gone
    if (m_host.running())
    {
        m_host.shutdown();
        for (const auto& [_, p] : m_players) auditLogout(p); // whoever didn't answer the goodbye
    }
    flushPersistence(); // after the disconnects: everyone's last state is in
}

glm::vec3 GameServer::spawnPoint(const net::ConnectedClient& c)
{
    float x, z;
    if (m_cfg.allowDebugSpawn && c.hello.hasDebugSpawn)
    {
        x = c.hello.debugSpawnX;
        z = c.hello.debugSpawnZ;
    }
    else
    {
        // Sunflower spiral around world spawn so players don't stack.
        const float k = static_cast<float>(m_joinCount);
        const float r = std::min(static_cast<float>(m_content.config.network.spawnRadius), 1.3f * std::sqrt(k));
        x = 0.5f + r * std::cos(k * 2.39996f);
        z = 0.5f + r * std::sin(k * 2.39996f);
        const glm::vec2 dry = m_generator->dryNear(x, z); // never in a lake or stream
        x = dry.x;
        z = dry.y;
    }
    ++m_joinCount;
    return {x, m_generator->surfaceHeight(floorToInt(x), floorToInt(z)) + 1.0f, z};
}

void GameServer::findStart()
{
    if (!m_cfg.startInTown) return;
    const auto t0 = Clock::now();
    const float reach = static_cast<float>(m_content.config.start.reach);
    m_start = findTownStart(*m_generator, reach);
    if (!m_start)
    {
        BQ_LOG_WARN("server", "no walled town with an inn within {:.0f} m of the origin: new characters start at world spawn", reach);
        return;
    }
    BQ_LOG_INFO("server", "new characters start in {} ({}), in the inn at {:.0f}, {:.0f}, {:.0f} ({} places, found in {:.0f} ms)", m_start->town,
        m_start->type, m_start->keeper.x, m_start->keeper.y, m_start->keeper.z, m_start->spots.size(), secondsSince(t0) * 1000.0);
}

// A debug spawn point's height needs the roads around it planned, up to a second for each new
// stretch of land. A load test's bots all use one: with the land planned first, its slowest tick is
// the server's own.
void GameServer::planDebugSpawns()
{
    if (!m_cfg.allowDebugSpawn || m_cfg.debugSpawnRadius <= 0) return;
    constexpr i32 kStep = 64;
    const auto t0 = Clock::now();
    const i32 r = m_cfg.debugSpawnRadius;
    for (i32 z = -r; z <= r; z += kStep)
        for (i32 x = -r; x <= r; x += kStep) m_jobs.submit([this, x, z]
        {
            m_generator->surfaceHeight(x, z);
        });
    m_jobs.waitIdle();
    BQ_LOG_INFO("server", "land for debug spawn points planned, {} m around spawn, in {:.0f} ms", r, secondsSince(t0) * 1000.0);
}

void GameServer::placeNew(Player& p, const net::ConnectedClient& c)
{
    if (!m_start || (m_cfg.allowDebugSpawn && c.hello.hasDebugSpawn))
    {
        p.sim.state.position = spawnPoint(c);
        return;
    }
    // One place after another, so people who start together don't stack. All face the innkeeper.
    const glm::vec3 at = m_start->spots[m_joinCount++ % m_start->spots.size()];
    const glm::vec3 to = m_start->keeper - at;
    p.sim.state.position = at;
    p.sim.yaw = std::atan2(to.x, -to.z);
    p.bind = {true, at, m_start->town};
}

void GameServer::onJoin(const net::ConnectedClient& c, net::ServerWelcome& w)
{
    BQ_FRAME_SECTION("a player joins");
    // Stage 17: it left during a fight and is still here. It is loaded like any other, from what it
    // has now, and keeps its place, its health and who is fighting it.
    std::optional<Player> old;
    if (const auto b = m_byAccount.find(persist::foldName(c.name)); b != m_byAccount.end())
        if (const auto it = m_players.find(b->second); it != m_players.end() && it->second.leaving())
        {
            saveLeaving(it->second);
            old = std::move(it->second);
            m_players.erase(it);
        }
    Player p;
    p.clientId = c.clientId;
    if (old) p.id = old->id;
    else do
        {
            p.id = m_nextEntity++;
            if (m_nextEntity == 0) m_nextEntity = 1;
        } while (p.id == 0 || m_byEntity.contains(p.id));
    p.name = c.name;
    p.color = playerColorFor(c.name);
    placeNew(p, c);
    p.joinedAt = m_now;
    p.address = c.address;
    p.view = std::make_unique<ClientView>(c.clientId, p.id);
    initPlayerItems(p);
    if (old)
    {
        p.cameBack = true;
        p.backRealm = old->realm;
        p.backPos = old->sim.state.position;
        p.returnPos = old->returnPos;
        p.sim.yaw = old->sim.yaw;
        if (old->realm == kOverworld)
        {
            p.sim.state = old->sim.state;
            p.settled = old->settled;
        }
        else p.sim.state.position = old->returnPos; // onJoined takes it back into the dungeon
        p.cooldownUntil = std::move(old->cooldownUntil);
        p.itemCooldownUntil = std::move(old->itemCooldownUntil);
        p.gcdUntil = old->gcdUntil;
        p.priestReadyAt = old->priestReadyAt;
        p.mutedUntil = old->mutedUntil;
        p.combat = old->combat;
        Combatant& me = m_reg.get<Combatant>(p.combat);
        me.realm = p.realm;
        me.statusVersionSent = ~0u; // the new client has none of them yet
        p.pendingMessages.push_back("Your character was still in the world.");
    }
    else p.combat = addCombatant(p.id, true, p.realm);
    m_reg.get<Combatant>(p.combat).clientId = c.clientId;
    m_reg.get<Combatant>(p.combat).position = p.sim.state.position;
    m_reg.get<Combatant>(p.combat).level = p.level;

    w.entityId = p.id;
    w.spawnX = p.sim.state.position.x;
    w.spawnY = p.sim.state.position.y;
    w.spawnZ = p.sim.state.position.z;
    w.spawnYaw = p.sim.yaw;
    w.aoiRadius = m_repl.aoiRadius;
    w.streamRadius = static_cast<u8>(std::clamp<int>(c.hello.streamRadius, 2, m_content.config.network.streamRadiusMax));
    w.allowFly = m_cfg.allowFly;

    m_byEntity[p.id] = c.clientId;
    if (!p.account.empty()) m_byAccount[p.account] = c.clientId;
    m_players.emplace(c.clientId, std::move(p));
}

void GameServer::onJoined(const net::ConnectedClient& c)
{
    if (auto it = m_players.find(c.clientId); it != m_players.end())
    {
        realmOf(it->second).streamer->addClient(c.clientId, c.hello.streamRadius, m_now);
        rememberAddress(holderOf(it->second.account), c.address); // Stage 16
        audit("login", it->second.account, {}, auditDetail({{"address", c.address}, {"account", holderOf(it->second.account)}}));
        onSocialJoin(it->second);
        if (it->second.cameBack && it->second.backRealm != kOverworld) movePlayerToRealm(it->second, it->second.backRealm, it->second.backPos);
        tellShutdown(it->second);
        sendWorldTime(c.clientId);
    }
}

void GameServer::onLeft(const net::ConnectedClient& c)
{
    m_logins.erase(c.clientId);
    auto it = m_players.find(c.clientId);
    if (it == m_players.end()) return;
    auditLogout(it->second);
    const Combatant* fighter = combatantOf(it->second.id);
    if (!m_closing && !it->second.expelled && m_cfg.leaveSeconds > 0.0 && fighter && fighter->inCombat(m_now)) startLeaving(it->second);
    else finishLeaving(c.clientId);
}

bool GameServer::isPlaying(const std::string& account) const
{
    const auto b = m_byAccount.find(account);
    if (b == m_byAccount.end()) return false;
    const auto it = m_players.find(b->second);
    return it != m_players.end() && !it->second.leaving();
}

// Logging out writes the character now (and keeps the newest copy for a reconnect).
void GameServer::saveLeaving(Player& p)
{
    persist::store::SaveRow row{p.account, recordOf(p), true};
    m_characters[p.account] = row.character;
    if (!m_io || p.account.empty()) return;
    std::vector<persist::store::SaveRow> rows{std::move(row)};
    m_io->post([rows = std::move(rows)](persist::Database& db)
    {
        persist::store::saveCharacters(db, rows);
    });
}

// Its client is gone, but not its fight: it stands there, doing nothing, for whoever is after it.
void GameServer::startLeaving(Player& p)
{
    p.leaveAt = m_now + m_cfg.leaveSeconds;
    BQ_LOG_INFO("server", "{} left during a fight: in the world for {:.0f} s more", p.name, m_cfg.leaveSeconds);
    if (p.cast.ability)
    {
        Caster cs = casterFor(p);
        interruptCast(cs, "");
    }
    cancelGather(p, {});
    endFishing(p, {});
    endTradeAndDuel(p);
    p.use = {};
    p.openLoot = {};
    p.lootPoseUntil = 0.0;
    p.sim.release();
    p.saveDirty = false;
    saveLeaving(p);
    realmOf(p).streamer->removeClient(p.clientId);
    for (auto& g : m_portalGroups) std::erase(g.members, p.clientId);
}

void GameServer::tickLeaving(double now)
{
    std::vector<u32> gone;
    for (const auto& [id, p] : m_players)
        if (p.leaving() && (m_closing || now >= p.leaveAt)) gone.push_back(id);
    for (const u32 id : gone) finishLeaving(id);
}

void GameServer::expel(Player& p, net::DisconnectReason reason, const std::string& text)
{
    p.expelled = true;
    if (p.leaving()) finishLeaving(p.clientId); // nobody to tell
    else m_host.kick(p.clientId, reason, text);
}

void GameServer::finishLeaving(u32 clientId)
{
    const auto it = m_players.find(clientId);
    if (it == m_players.end()) return;
    const net::NetId id = it->second.id;
    onSocialLeave(it->second);
    if (const Combatant* me = combatantOf(id); me && !me->alive() && me->diedAt >= 0.0)
    { // Stage 17: the dead come back where Respawn would have put them, not where they fell
        respawnPlayer(it->second);
        it->second.settled = true;
    }
    saveLeaving(it->second);
    realmOf(it->second).streamer->removeClient(clientId);
    removeCombatant(id);
    m_byEntity.erase(id);
    if (auto a = m_byAccount.find(it->second.account); a != m_byAccount.end() && a->second == clientId) m_byAccount.erase(a);
    m_players.erase(it);
    for (auto& [_, p] : m_players) p.view->forget(id);
    for (auto& g : m_portalGroups) std::erase(g.members, clientId);
}

void GameServer::service(double now, u64 tick)
{
    m_now = now;
    m_unixAtNow = std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
    BQ_FRAME_SECTION("network");
    m_host.service(now, tick, 0);
    m_serviceTick = tick;
    BQ_FRAME_SECTION("logins");
    pumpLogins(tick);
}

void GameServer::handleMessages(double now)
{
    for (auto& m : m_host.takeMessages())
    {
        auto type = net::peekType(m.data);
        if (type && !actionAllowance(m.clientId, *type, m.data)) continue; // Stage 16 milestone 11
        if (type && m_lobby.contains(m.clientId))
        {
            handleLobbyMessage(m.clientId, *type, m.data);
            continue;
        }
        auto it = m_players.find(m.clientId);
        if (it == m_players.end() || !type) continue;
        switch (*type)
        {
            case net::MessageType::InputBatch:
                if (auto b = net::decodeInputBatch(m.data)) it->second.sim.receive(*b, now);
                break;
            case net::MessageType::PlayerAction:
                if (auto a = net::decodePlayerAction(m.data)) handleAction(it->second, *a);
                else BQ_LOG_DEBUG("server", "client {}: malformed PlayerAction", m.clientId);
                break;
            case net::MessageType::CastRequest:
                if (auto c = net::decodeCastRequest(m.data)) handleCast(it->second, *c);
                else BQ_LOG_DEBUG("server", "client {}: malformed CastRequest", m.clientId);
                break;
            case net::MessageType::ChatSend:
                if (auto c = net::decodeChatSend(m.data)) handleChat(it->second, *c);
                else BQ_LOG_DEBUG("server", "client {}: malformed ChatSend", m.clientId);
                break;
            case net::MessageType::ModCommand: // Stage 16
                if (auto c = net::decodeModCommand(m.data)) handleModCommand(it->second, *c);
                else BQ_LOG_DEBUG("server", "client {}: malformed ModCommand", m.clientId);
                break;
            case net::MessageType::MailSend: // Stage 12
                if (auto s = net::decodeMailSend(m.data)) handleMailSend(it->second, *s);
                else BQ_LOG_DEBUG("server", "client {}: malformed MailSend", m.clientId);
                break;
            case net::MessageType::ChunkRequest:
                if (auto r = net::decodeChunkRequest(m.data)) realmOf(it->second).streamer->onChunkRequest(m.clientId, *r);
                break;
            default:
                BQ_LOG_DEBUG("server", "client {}: unexpected message type {}", m.clientId, static_cast<int>(*type));
                break;
        }
    }
}

void GameServer::applyTestEdits()
{
    // A 6-block cobblestone pillar topped with a lantern, 4 m from world spawn.
    const i32 x = 4, z = 4;
    const i32 base = static_cast<i32>(std::floor(m_generator->surfaceHeight(x, z)));
    const auto cobble = m_content.blockRegistry.find("cobblestone");
    const auto lantern = m_content.blockRegistry.find("lantern");
    if (!cobble) return;
    ServerWorld& w = world();
    for (i32 y = 0; y < 6; ++y) w.setVoxel(x, base + y, z, Voxel::make(*cobble));
    if (lantern) w.setVoxel(x, base + 6, z, Voxel::make(*lantern));
    BQ_LOG_INFO("server", "test edits: pillar at {}, {}, {} (column version {})", x, base, z, w.version({0, 0}));
}

void GameServer::tick(u64 tickIndex, double now)
{
    if (m_secondStart < 0.0)
    {
        m_secondStart = now;
        m_trafficAtSecond = m_host.traffic();
    }
    const auto t0 = Clock::now();
    // The sim split (docs/LOAD_TESTING.md): each part's time this tick, summed per second.
    auto lap = Clock::now();
    auto mark = [&](SimPart part)
    {
        const auto t = Clock::now();
        m_simParts[static_cast<size_t>(part)] += std::chrono::duration<double, std::milli>(t - lap).count();
        lap = t;
        // Stage 17: the parts run in the enum's order; a slow tick's log names them too.
        FrameWatch::step(part == SimPart::ItemSync ? "replication" : kSimPartNames[static_cast<size_t>(part) + 1]);
    };
    BQ_FRAME_SECTION(kSimPartNames[0]);
    if (m_timersRelative)
    { // timers loaded from disk count from now
        for (auto& t : m_realms.at(kOverworld)->timers) t.at += now;
        m_timersRelative = false;
    }
    tickLeaving(now);
    handleMessages(now);
    mark(SimPart::Messages);

    // ---- world: keep the simulation radius around every player loaded ---------------------------
    const i32 sr = m_content.config.network.simRadius;
    for (const auto& [_, p] : m_players)
    {
        const ColumnCoord c = columnOf(p.sim.state.position);
        ServerWorld& w = *realmOf(p).world;
        for (i32 dz = -sr; dz <= sr; ++dz)
            for (i32 dx = -sr; dx <= sr; ++dx) w.require({c.x + dx, c.z + dz}, now);
    }
    if (m_cfg.testEdits && !m_editsApplied)
    {
        world().require({0, 0}, now);
        if (world().loaded({0, 0}))
        {
            applyTestEdits();
            m_editsApplied = true;
        }
    }
    for (auto& [_, r] : m_realms) r->world->update(now);
    mark(SimPart::World);

    // ---- simulation ---------------------------------------------------------------------------
    for (auto& [_, p] : m_players)
    {
        auto& s = p.sim.state;
        Realm& realm = realmOf(p);
        VoxelCollision collision(*realm.world, &m_content.blockRegistry);
        const bool ready = realm.world->columnReadyAt(s.position.x, s.position.z);
        if (ready && !p.settled)
        {
            for (int i = 0; i < 64 && collision.overlapsSolid(characterBox(s.position, m_simCfg.params)); ++i) s.position.y += 1.0f;
            p.settled = true;
        }
        PlayerSimConfig pc = m_simCfg;
        pc.params = p.params; // stat-scaled movement
        if (const Combatant* c = combatantOf(p.id))
        {
            pc.limits.immobile = !c->alive() || c->statuses.rooted();
            pc.limits.canDodge = c->vitals.stamina >= kDodgeStaminaCost;
            pc.limits.canSprint = pc.limits.canClimb = !c->exhausted;
            if (mountOf(p.id)) pc.limits.canClimb = false; // Stage 15: riders don't climb
        }
        p.sim.tick(collision, ready, now, pc);
        if (s.position.y < static_cast<float>(kWorldMinY) - 16.0f)
        { // fell out of the world
            s.position = {s.position.x, realm.source->surfaceHeight(floorToInt(s.position.x), floorToInt(s.position.z)) + 2.0f, s.position.z};
            s.velocity = glm::vec3(0.0f);
            p.settled = false;
            p.sim.resetInputs(p.sim.lastAppliedSeq());
            m_host.send(p.clientId, net::Channel::Control, net::encode(net::ServerCorrection{s.position, p.sim.lastAppliedSeq()}));
        }
    }
    mark(SimPart::Movement);
    // ---- gameplay: gathering / timers, events -> Lua, then inventory / stats / appearance sync ---
    restoreCreatureTimers(); // Stage 16
    tickWorldGameplay(now);
    mark(SimPart::WorldGameplay);
    tickWater(tickIndex);
    mark(SimPart::Water);
    tickCombat(now, static_cast<u32>(tickIndex));
    mark(SimPart::Combat);
    tickAbilities(now);
    tickDungeons(now);
    mark(SimPart::Abilities);
    tickSocial(now);
    tickGroupLoot(now); // Stage 15
    tickRaids(now);     // Stage 15
    tickWorldBosses(now); // Stage 15
    tickMounts();         // Stage 15
    tickFishing(now);
    tickAchievements(now); // Stage 15     // Stage 15
    tickEconomy(now);
    tickAudit(); // Stage 16
    tickShutdown();
    mark(SimPart::SocialEconomy);
    tickShifts(now); // Stage 11: service posts change shifts
    mark(SimPart::Shifts);
    tickBank();
    tickVaults();
    tickCaravans();
    tickSkills();
    tickReputation();
    tickExploration(now);
    mark(SimPart::Progress);
    tickQuests(now);
    tickConsumables(now);
    mark(SimPart::Quests);
    tickTriggers();
    m_events.dispatch(m_scripts.get());
    if (m_scripts && m_cfg.scriptHotReload && tickIndex % 20 == 0) m_scripts->pollHotReload();
    mark(SimPart::Scripts);
    for (auto& [_, p] : m_players) syncPlayerItems(p);
    mark(SimPart::ItemSync);
    const auto t1 = Clock::now();

    // ---- replication --------------------------------------------------------------------------
    // One entity map for everyone (ids are unique across realms), one spatial grid per realm, so
    // a player's view only ever finds entities of their own realm.
    EntityTable& entities = m_replicated;
    entities.clear();
    entities.reserve(m_players.size() + m_combatIds.size());
    std::unordered_map<u32, SpatialGrid> grids;
    auto gridFor = [&](u32 realmId) -> SpatialGrid&
    { return grids.try_emplace(realmId, m_repl.cellSize).first->second; };
    for (const auto& [_, p] : m_players)
    {
        const auto& s = p.sim.state;
        u8 flags = 0;
        if (s.onGround) flags |= net::kEntityOnGround;
        if (s.flying) flags |= net::kEntityFlying;
        if (p.sim.sprinting() && !p.sim.climbing()) flags |= net::kEntitySprinting;
        if (s.climbing) flags |= net::kEntityClimbing | static_cast<u8>((s.climbDir & 3) << net::kEntityClimbDirShift);
        if (s.jumpLock) flags |= net::kEntityJumpLock;
        if (s.climbAuto) flags |= net::kEntityAutoClimb;
        ReplicatedEntity r{p.id, s.position, p.sim.yaw, flags, p.name, p.color, &p.appearance};
        if (const Combatant* c = combatantOf(p.id))
        {
            if (c->alive() && !s.climbing && (p.openLoot.source == net::LootSource::Creature || now < p.lootPoseUntil))
                r.flags |= net::kEntityLooting;
            r.level = static_cast<u8>(std::clamp(c->level, 1, 255));
            r.health = c->healthByte();
            r.state = c->stateBits(now);
            r.hidden = c->statuses.hidden(); // Stage 14
        }
        r.party = p.party;
        entities.set(r);
        gridFor(p.realm).insert(p.id, s.position);
    }
    for (auto [e, c, cr] : m_reg.view<const Combatant, const Creature>().each())
    {
        ReplicatedEntity r{c.id, c.position, c.yaw, static_cast<u8>(cr.body.onGround ? net::kEntityOnGround : 0), cr.def->name, cr.def->color, nullptr};
        if (!c.alive() && !cr.lootEmpty()) r.flags |= net::kEntityLootable; // Stage 15: any pool (Personal pools show to all)
        r.kind = net::EntityKind::Creature;
        r.archetype = ItemDatabase::hashId(cr.def->id);
        r.level = static_cast<u8>(std::clamp(c.level, 1, 255));
        r.health = c.healthByte();
        r.state = c.stateBits(now);
        if (cr.windupUntil >= 0.0) r.state |= net::kStateWindup;
        // Deterministic per-creature seed so all clients composite the exact same mob/NPC look.
        const u64 realmSeed = m_realms.contains(c.realm) ? m_realms.at(c.realm)->seed : 0ull;
        r.appearanceSeed = static_cast<u32>((realmSeed * 0x9E3779B97F4A7C15ull) ^ (static_cast<u64>(c.id) * 0xBF58476D1CE4E5B9ull) ^ r.archetype);
        if (r.appearanceSeed == 0u) r.appearanceSeed = 1u;
        entities.set(r);
        gridFor(c.realm).insert(c.id, c.position);
    }
    for (auto& [_, p] : m_players)
    {
        if (p.leaving()) continue; // Stage 17: nobody is looking
        net::Snapshot head;
        head.serverTick = static_cast<u32>(tickIndex);
        head.lastInputSeq = p.sim.lastAppliedSeq();
        head.selfPosition = p.sim.state.position;
        head.selfVelocity = p.sim.state.velocity;
        const ReplicatedEntity& self = *entities.find(p.id);
        head.selfFlags = self.flags;
        if (const Combatant* c = combatantOf(p.id))
        {
            auto u16of = [](double v)
            { return static_cast<u16>(std::clamp(std::ceil(v), 0.0, 65535.0)); };
            head.self.health = u16of(c->vitals.health);
            head.self.maxHealth = u16of(c->vitals.maxHealth);
            head.self.stamina = u16of(c->vitals.stamina);
            head.self.maxStamina = u16of(c->vitals.maxStamina);
            head.self.mana = u16of(c->vitals.mana);
            head.self.maxMana = u16of(c->vitals.maxMana);
            const double air = c->vitals.maxBreath > 0.0 ? c->vitals.breath / c->vitals.maxBreath : 1.0;
            head.self.breath = static_cast<u8>(std::lround(std::clamp(air, 0.0, 1.0) * 255.0));
            head.self.maxBreath = static_cast<u8>(std::clamp(std::lround(c->vitals.maxBreath), 1L, 255L));
            head.self.state = self.state;
            if (c->statuses.rooted()) head.self.state |= net::kStateStunned; // the client stops predicting movement
        }
        const auto& ps = p.sim.state;
        head.self.dodgeSteps = ps.dodgeSteps;
        head.self.dodgeCooldown = ps.dodgeCooldown;
        head.self.dodgeDirX = static_cast<i8>(std::lround(ps.dodgeDir.x * 127.0f));
        head.self.dodgeDirZ = static_cast<i8>(std::lround(ps.dodgeDir.y * 127.0f));
        p.view->setParty(p.party);
        auto out = p.view->update(entities, gridFor(p.realm), head, now, m_repl);
        for (const auto& r : out.reliable) m_host.send(p.clientId, net::Channel::Control, r, true);
        // Stage 14: what's on an entity coming into view (a hidden player drawn faint, buffs on a foe);
        // later changes reach everyone who sees it (sendCombatTraffic).
        for (net::NetId id : out.spawned)
            if (const Combatant* c = combatantOf(id); c && !c->statuses.active().empty())
                m_host.send(p.clientId, net::Channel::Control, statusPacket(*c), true);
        m_host.send(p.clientId, net::Channel::State, out.snapshot, false);
        m_snapshotBytes += out.snapshot.size();
        m_knownAcc += p.view->stats().known;
        m_oldestMax = std::max(m_oldestMax, p.view->stats().oldestUpdate);
        ++m_knownSamples;
    }
    sendCombatTraffic(); // after spawns, so clients know both sides of every event
    m_removedEntities.clear();
    const auto t2 = Clock::now();

    // ---- chunk streaming ----------------------------------------------------------------------
    FrameWatch::step("streaming");
    for (auto& [realmId, r] : m_realms)
    {
        std::unordered_map<u32, glm::vec3> positions;
        for (const auto& [id, p] : m_players)
            if (p.realm == realmId) positions[id] = p.sim.state.position;
        r->streamer->update(
            positions, now, [this](u32 id, const net::Packet& pk)
        { m_host.send(id, net::Channel::Stream, pk, true); },
            [this](u32 id)
        {
            return m_host.reliableBytesInFlight(id);
        });
    }
    m_host.flush();
    const auto t3 = Clock::now();

    FrameWatch::step("saving");
    // ---- persistence: hand changed characters and world edits to the I/O thread ----------------
    if (now - m_lastFlush >= m_cfg.saveInterval)
    {
        const bool all = now - m_lastPositionSave >= m_cfg.positionSaveInterval;
        if (all) m_lastPositionSave = now;
        flushCharacters(all);
        flushWorld();
        saveCreatureTimers();
    }

    // ---- metrics ------------------------------------------------------------------------------
    m_tickMs.push_back(Seconds(t3 - t0).count() * 1000.0);
    m_simAcc += Seconds(t1 - t0).count() * 1000.0;
    m_replAcc += Seconds(t2 - t1).count() * 1000.0;
    m_streamAcc += Seconds(t3 - t2).count() * 1000.0;
    if (now - m_secondStart >= 1.0)
    {
        ServerSecond s;
        s.time = now;
        s.duration = now - m_secondStart;
        s.ticks = static_cast<u32>(m_tickMs.size());
        std::vector<double> sorted = m_tickMs;
        std::sort(sorted.begin(), sorted.end());
        double sum = 0;
        for (double v : sorted) sum += v;
        if (!sorted.empty())
        {
            s.tickAvgMs = sum / static_cast<double>(sorted.size());
            s.tickP99Ms = sorted[std::min(sorted.size() - 1, static_cast<size_t>(0.99 * static_cast<double>(sorted.size())))];
            s.tickMaxMs = sorted.back();
            s.simMs = m_simAcc / static_cast<double>(sorted.size());
            s.replicationMs = m_replAcc / static_cast<double>(sorted.size());
            s.streamMs = m_streamAcc / static_cast<double>(sorted.size());
        }
        s.players = static_cast<u32>(m_players.size());
        for (const auto& [_, p] : m_players)
            if (const Combatant* c = combatantOf(p.id); c && c->statuses.hidden()) ++s.hiddenPlayers;
        for (const auto& [_, st] : m_worldBosses)
            if (st.alive)
            {
                ++s.worldBossesUp;
                s.worldBossFighters += static_cast<u32>(st.fighters.size());
            }
        s.worldBossRises = std::exchange(m_worldBossRises, 0);
        s.worldBossKills = std::exchange(m_worldBossKills, 0);
        const auto tr = m_host.traffic();
        s.wireSent = tr.wireBytesSent - m_trafficAtSecond.wireBytesSent;
        s.sealedSent = tr.sealedSent - m_trafficAtSecond.sealedSent;
        s.sealedReceived = tr.sealedReceived - m_trafficAtSecond.sealedReceived;
        s.wireReceived = tr.wireBytesReceived - m_trafficAtSecond.wireBytesReceived;
        s.datagramsSent = tr.datagramsSent - m_trafficAtSecond.datagramsSent;
        s.datagramsReceived = tr.datagramsReceived - m_trafficAtSecond.datagramsReceived;
        s.snapshotBytes = m_snapshotBytes;
        s.socialBytes = m_socialBytes;
        s.marketSearches = m_marketSearches; // Stage 13 milestone 13
        s.marketSearchMs = m_marketSearchMs;
        s.marketSearchMaxMs = m_marketSearchMaxMs;
        s.marketBytes = m_marketBytes;
        std::tie(s.goldMade, s.goldSunk) = m_gold.takeSecond(); // Stage 13 milestone 11
        u64 streamed = m_streamBytesRetired;
        for (const auto& [_, r] : m_realms)
        {
            streamed += r->streamer->stats().bytes;
            const auto ws = r->world->stats();
            s.columnsLoaded += ws.loaded;
            s.generating += ws.generating;
        }
        s.streamBytes = streamed - m_streamBytesAtSecond;
        s.avgEntitiesKnown = m_knownSamples ? m_knownAcc / m_knownSamples : 0.0;
        s.maxOldestUpdate = m_oldestMax;
        s.ioMaxMs = m_io ? m_io->takeMaxJobMs() : 0.0;
        s.tickSamples = m_tickMs;
        for (size_t i = 0; i < kSimPartCount; ++i) s.simParts[i] = sorted.empty() ? 0.0 : m_simParts[i] / static_cast<double>(sorted.size());
        m_simParts.fill(0.0);
        s.creatures = sorted.empty() ? 0.0 : static_cast<double>(m_creatureTicks) / static_cast<double>(sorted.size());
        m_creatureTicks = 0;
        s.pathSearches = sorted.empty() ? 0.0 : static_cast<double>(m_pathSearches) / static_cast<double>(sorted.size());
        m_pathSearches = 0;
        m_seconds.push_back(std::move(s));

        m_tickMs.clear();
        m_simAcc = m_replAcc = m_streamAcc = 0;
        m_snapshotBytes = 0;
        m_socialBytes = 0;
        m_marketSearches = 0;
        m_marketSearchMs = m_marketSearchMaxMs = 0.0;
        m_marketBytes = 0;
        m_streamBytesAtSecond = streamed;
        m_trafficAtSecond = tr;
        m_knownAcc = 0;
        m_knownSamples = 0;
        m_oldestMax = 0;
        m_secondStart = now;
    }
}

std::vector<ServerSecond> GameServer::takeSeconds()
{
    std::vector<ServerSecond> out;
    out.swap(m_seconds);
    return out;
}

std::vector<GameServer::PlayerInfo> GameServer::players() const
{
    std::vector<PlayerInfo> out;
    for (const auto& [id, p] : m_players) out.push_back({id, p.id, p.sim.state.position, p.sim.lastAppliedSeq()});
    return out;
}

} // namespace bq::sim
