#include "ServerApp.h"

#include "bq/core/Clock.h"
#include "bq/core/ConsoleInput.h"
#include "bq/core/FrameWatch.h"
#include "bq/core/Log.h"
#include "bq/core/Platform.h"
#include "bq/core/Version.h"
#include "bq/net/Crypto.h"
#include "bq/worldgen/WorldPreview.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <map>
#include <thread>

namespace bq::server
{

namespace
{

const char* passFail(bool ok) { return ok ? "PASS" : "FAIL"; }

// UDP + IPv4 headers per datagram: ENet's totals don't include them.
constexpr double kUdpIpHeader = 28.0;
constexpr double kMarketSearchAvgMs = 1.0; // Stage 13 milestone 13: a search of the whole market, on average
constexpr double kMarketSearchMaxMs = 10.0; // and the slowest
constexpr double kSlowTickMs = 150.0;        // Stage 17: ticks this long are logged with what they did

} // namespace

bool ServerApp::init()
{
    if (!vfs::initAssetSystem(m_assets, m_cli)) return false;
    BQ_LOG_INFO("server", "asset mode: {}", vfs::nameOf(m_assets.mode));

    std::string err;
    auto content = loadGameContent(m_assets.vfs, &err);
    if (!content)
    {
        BQ_LOG_ERROR("server", "content load failed: {}", err);
        return false;
    }
    m_content = std::move(*content);

    // Deterministic world: the seed comes from game.json unless overridden with --seed.
    m_worldSeed = m_cli.has("seed") ? std::stoull(m_cli.getOr("seed", "0")) : m_content.config.worldSeed;
    m_previewGen = std::make_unique<WorldGenerator>(m_worldSeed, m_content.worldgen, m_content.blockRegistry, m_content.stamps);
    {
        const auto t0 = Clock::now();
        const auto pois = placementsAround(*m_previewGen, 0, 0, 1024);
        BQ_LOG_INFO("world", "seed {}: {} POIs within 1 km of spawn, digest {:016x} ({:.0f} ms)", m_worldSeed, pois.size(),
            placementDigest(pois), secondsSince(t0) * 1000.0);
        for (const auto& p : pois) BQ_LOG_DEBUG("world", "  {}", describePlacement(p));
        for (const auto& t : townsAround(*m_previewGen, 0, 0, 1024))
            BQ_LOG_INFO("world", "  town {} ({}) at {}, {}: {} parts", t->site.name, t->site.def->id, t->site.centerX, t->site.centerZ, t->parts.size());
    }
    if (m_cli.has("gen-preview")) return true; // no networking needed for the preview

    const auto& cfg = m_content.config;
    m_tickRate = static_cast<u32>(m_cli.getIntOr("tick-rate", static_cast<int>(cfg.tickRate)));
    if (m_tickRate == 0) m_tickRate = 20;

    sim::GameServerConfig gc;
    gc.host.port = static_cast<u16>(m_cli.getIntOr("port", cfg.defaultPort));
    gc.host.maxPlayers = static_cast<u32>(m_cli.getIntOr("max-players", static_cast<int>(cfg.maxPlayers)));
    gc.host.protocolVersion = net::kProtocolVersion;
    gc.host.contentHash = m_content.contentHash;
    gc.host.tickRate = m_tickRate;
    gc.host.serverName = m_cli.getOr("name", cfg.name + " Dev Server");
    // --bind 127.0.0.1 keeps local dev runs off the network (and avoids firewall prompts).
    gc.host.bindLoopbackOnly = m_cli.getOr("bind", "") == "127.0.0.1";
#if defined(BQ_SHIPPING)
    gc.allowFly = m_cli.has("allow-fly");
#else
    gc.allowFly = !m_cli.has("no-fly");
#endif
    gc.allowDebugSpawn = m_cli.has("allow-debug-spawn");
    gc.debugSpawnRadius = static_cast<i32>(m_cli.getIntOr("plan-debug-spawns", 0));
    gc.streamFull = m_cli.has("stream-full");
    gc.testEdits = m_cli.has("test-edits");
    gc.vfs = &m_assets.vfs;
    // Stage 6A persistence: one data folder per world seed (docs/PERSISTENCE.md). --no-save runs
    // without one (nothing is read or written); --data-dir picks another folder.
    if (!m_cli.has("no-save"))
    {
        gc.dataDir = m_cli.has("data-dir") ? std::filesystem::path(m_cli.getOr("data-dir", "")) : m_assets.paths.cacheRoot / "server" / std::format("world_{}", m_worldSeed);
        // Stage 14 milestone 12: load tests start from new characters (--no-legacy-import), not the
        // Stage 4 bot files, so their bots choose classes and start at --start-level.
        if (!m_cli.has("no-legacy-import")) gc.legacyCharacterDir = m_assets.paths.cacheRoot / "server" / "characters";
    }
    // The arena is test content (load tests run Release), so every build accepts it.
    gc.combatArena = m_cli.has("combat-arena");
    gc.arenaCreatures = std::clamp(m_cli.getIntOr("arena-creatures", 0), 0, 256);
    // Stage 14 milestone 12: with the arena, load tests start characters higher in any build, so
    // classes have their kits (Dev builds accept --start-level on its own, below).
    if (gc.combatArena) gc.startLevel = std::clamp(m_cli.getIntOr("start-level", 1), 1, 100);
    // Stage 17: where new characters start (game.json start.place; docs/TOWNS.md#where-new-characters-start).
    gc.startInTown = cfg.start.inTown;
    if (const auto place = m_cli.get("start-place"))
    {
        if (*place != "town" && *place != "origin")
        {
            BQ_LOG_ERROR("server", "--start-place must be town or origin, not '{}'", *place);
            return false;
        }
        gc.startInTown = *place == "town";
    }
    gc.communityLoad = m_cli.has("community-load"); // Stage 12 load test: likewise
    gc.marketLoad = m_cli.has("market-load");       // Stage 13 load test: the market from anywhere, and a large one
    gc.marketSeed = gc.marketLoad ? std::clamp(m_cli.getIntOr("market-seed", 10000), 0, 200000) : 0;
    gc.worldBossLoad = m_cli.has("world-boss-load"); // Stage 15 load test: a world boss by the crowd
    gc.poiCreatures = !m_cli.has("no-poi-creatures"); // Stage 5: camps and ruins have creatures
    gc.wanderingMobs = !m_cli.has("no-wandering-mobs"); // biome mobs roam near players (docs/AI_AND_NAVIGATION.md)
    gc.worldBosses = !m_cli.has("no-world-bosses");     // Stage 15 (docs/COMBAT.md#world-bosses)
    if (m_cli.has("world-boss-scale")) gc.worldBossTimerScale = std::clamp(std::stod(m_cli.getOr("world-boss-scale", "1")), 0.0001, 10.0); // play tests: 0.01 = minutes
    gc.dungeonPortal = m_cli.get("dungeon-portal").value_or("");  // a portal to this dungeon near spawn (play tests)
#if !defined(BQ_SHIPPING)
    gc.devCommands = m_cli.has("dev-commands");
    gc.noAggro = m_cli.has("no-aggro");
    gc.startLevel = std::clamp(m_cli.getIntOr("start-level", 1), 1, 100);
    gc.debugPaths = m_cli.has("debug-paths");
    gc.devVendors = m_cli.has("dev-vendors");
    gc.devBroker = m_cli.has("dev-broker"); // Stage 13 play test: a Broker by spawn
    gc.devStables = m_cli.has("dev-stables"); // Stage 15 play test: a Stablemaster by spawn
    if (m_cli.has("time")) gc.startHour = std::clamp(std::stod(m_cli.getOr("time", "8")), 0.0, 23.99); // the hour the clock starts at
    gc.townFolk = !m_cli.has("no-townsfolk");
#endif
#if !defined(BQ_SHIPPING)
    gc.scriptHotReload = !m_cli.has("no-hot-reload");
    if (m_cli.has("starter-kit")) gc.starterKit = sim::demoStarterKit();
    gc.demoGear = m_cli.has("demo-gear");
    gc.spawnStations = m_cli.has("spawn-stations");
    gc.skillGates = !m_cli.has("no-skill-gates"); // Stage 10: gather and craft anything at any skill level
#endif
    m_dataDir = gc.dataDir;
    // Stage 16 (ADR-0031): the server's identity key, kept with its world so clients that saw it
    // before trust it again. --identity-key picks another file; with neither (--no-save) the
    // server makes a new one each run.
    if (const auto keyFile = m_cli.has("identity-key") ? std::filesystem::path(m_cli.getOr("identity-key", "")) : (gc.dataDir.empty() ? std::filesystem::path() : gc.dataDir / "server_identity.key");
        !keyFile.empty())
    {
        net::crypto::IdentityKey id;
        bool created = false;
        if (!net::crypto::loadOrCreateIdentity(keyFile, id, &created))
        {
            BQ_LOG_ERROR("server", "cannot load or make the server identity key {}", keyFile.generic_string());
            return false;
        }
        BQ_LOG_INFO("server", "{} server identity key {} (fingerprint {})", created ? "made a new" : "loaded the",
            keyFile.generic_string(), net::crypto::fingerprint(id.publicKey));
        gc.host.identity = id;
    }
    gc.maxCharacters = static_cast<u32>(std::clamp(m_cli.getIntOr("max-characters", 4), 1, 32));
    // Stage 16 milestone 11: per address (0 = no limit).
    gc.host.maxPerAddress = static_cast<u32>(std::max(0, m_cli.getIntOr("max-per-address", 4)));
    gc.host.connectsPerMinute = static_cast<u32>(std::max(0, m_cli.getIntOr("connects-per-minute", 10)));
    gc.host.limitLoopback = m_cli.has("limit-loopback");
    gc.auditDays = std::clamp(m_cli.getIntOr("audit-days", 90), 1, 3650); // Stage 16 milestone 9
    BQ_LOG_INFO("server", "saving to {}", gc.dataDir.empty() ? std::string("nowhere (--no-save)") : gc.dataDir.generic_string());
    BQ_LOG_INFO("server", "max characters per player: {}", gc.maxCharacters);

    // Optional Master Server registration & heartbeat (Milestone 2).
    if (const auto masterUrl = m_cli.get("master-url"); masterUrl && !masterUrl->empty())
    {
        net::MasterServerConfig mc;
        mc.url = *masterUrl;
        if (const auto s = m_cli.get("server-secret"); s && !s->empty())
            mc.serverSecret = *s;
        else if (const char* env = std::getenv("BQ_SERVER_SECRET"))
            mc.serverSecret = env;
        log::hide(mc.serverSecret);
        mc.serverName = gc.host.serverName;
        mc.publicHost = m_cli.getOr("public-host", "127.0.0.1");
        mc.port = gc.host.port;
        mc.region = m_cli.getOr("region", "Local");
        mc.maxPlayers = gc.host.maxPlayers;
        mc.maxCharacters = gc.maxCharacters;
        // Stage 16 milestone 5: listed with the server, so clients can check it's this one.
        if (!gc.host.identity)
        {
            net::crypto::IdentityKey id;
            if (!net::crypto::generateIdentity(id))
            {
                BQ_LOG_ERROR("server", "cannot make a server identity key");
                return false;
            }
            gc.host.identity = id;
        }
        mc.publicKey = net::crypto::keyToHex(gc.host.identity->publicKey);
        mc.version = BQ_VERSION; // Stage 17 milestone 11: games of another version see it in the list
        mc.protocolVersion = gc.host.protocolVersion;
        mc.contentHash = gc.host.contentHash;
        mc.heartbeatSeconds = std::clamp(m_cli.getIntOr("heartbeat-seconds", 30), 5, 300);

        if (mc.serverSecret.empty())
        {
            BQ_LOG_ERROR("master", "--master-url is set but no server secret was provided (--server-secret or BQ_SERVER_SECRET)");
            return false;
        }
        m_master = std::make_unique<net::MasterClient>(std::move(mc));
    }
    // Stage 16 milestone 2: --auth key (a name per key file, ADR-0023) or master (Master Server
    // session tokens). Master by default with --master-url.
    const std::string auth = m_cli.getOr("auth", m_master ? "master" : "key");
    if (auth == "master")
    {
        if (!m_master)
        {
            BQ_LOG_ERROR("server", "--auth master needs --master-url (and a server secret)");
            return false;
        }
        gc.auth = sim::AuthMode::Master;
        gc.master = m_master.get();
    }
    else if (auth != "key")
    {
        BQ_LOG_ERROR("server", "--auth must be key or master, not '{}'", auth);
        return false;
    }
    BQ_LOG_INFO("server", "logins: {}", gc.auth == sim::AuthMode::Master ? "Master Server session tokens" : "key files (ADR-0023)");
    BQ_LOG_INFO("server", "fly {}, debug spawn {}, stream {}{}", gc.allowFly ? "allowed" : "off", gc.allowDebugSpawn ? "on" : "off",
        gc.streamFull ? "FULL (every chunk as data)" : "hybrid", gc.testEdits ? ", test edits" : "");

    m_jobs = std::make_unique<JobSystem>(static_cast<u32>(std::max(0, m_cli.getIntOr("workers", 0))));
    m_game = std::make_unique<sim::GameServer>(m_content, m_worldSeed, *m_jobs, gc);

    m_warmup = m_cli.getIntOr("stats-warmup", 15);
    if (auto csv = m_cli.get("stats-csv"))
    {
        m_csv.open(*csv);
        if (m_csv)
            m_csv << "time,players,ticks,tick_avg_ms,tick_p99_ms,tick_max_ms,sim_ms,replication_ms,stream_ms,"
                     "wire_sent,wire_received,datagrams_sent,datagrams_received,snapshot_bytes,stream_bytes,"
                     "columns_loaded,generating,avg_entities_known,max_oldest_update_s,social_bytes,gold_made,gold_sunk,"
                     "market_searches,market_search_ms,market_search_max_ms,market_bytes,hidden_players,"
                     "world_bosses_up,world_boss_fighters\n";
        else
            BQ_LOG_WARN("server", "cannot write stats CSV {}", *csv);
    }
    // Stage 16 milestone 8: the first admin (admins grant other roles in game). The character must
    // exist: a name nobody has yet could be taken by anyone.
    if (const auto name = m_cli.get("grant-admin"); name && !name->empty())
    {
        const auto r = m_game->runServerCommand(std::format("role \"{}\" admin", *name));
        if (!r.ok) BQ_LOG_ERROR("server", "--grant-admin {}: {}", *name, r.message);
    }
    if (!m_game->start()) return false;
    if (m_master) m_master->start(static_cast<u32>(m_game->playerCount()));
    return true;
}

int ServerApp::writeGenPreview()
{
    const i32 radius = m_cli.getIntOr("radius", 1024);
    const i32 mpp = m_cli.getIntOr("preview-scale", 2);
    const auto t0 = Clock::now();
    // --preview-center x,z (default the origin), e.g. a town's centre from the startup log.
    i32 cx = 0, cz = 0;
    if (auto c = m_cli.get("preview-center"); c && c->find(',') != std::string::npos)
    {
        cx = std::stoi(c->substr(0, c->find(',')));
        cz = std::stoi(c->substr(c->find(',') + 1));
    }
    const auto img = renderWorldPreview(*m_previewGen, cx, cz, radius, mpp);
    std::string name = m_cli.getOr("gen-preview", "");
    if (name.empty()) name = "world_preview.png";
    const auto out = m_assets.paths.cacheRoot / "debug" / name;
    const bool ok = out.extension() == ".ppm" ? writePpm(img, out) : writePng(img, out);
    if (!ok)
    {
        BQ_LOG_ERROR("server", "could not write {}", out.string());
        return 1;
    }
    const auto pois = placementsAround(*m_previewGen, cx, cz, radius);
    const auto towns = townsAround(*m_previewGen, cx, cz, radius);
    for (const auto& t : towns)
        BQ_LOG_INFO("world", "  town {} ({}) at {}, {}: {} parts, {}", t->site.name, t->site.def->id, t->site.centerX, t->site.centerZ, t->parts.size(),
            t->log.empty() ? std::string() : t->log.back());
    // A close-up preview (a town or two) prints each layout script's log: the tuning loop for town scripts.
    if (towns.size() <= 2)
        for (const auto& t : towns)
            for (const auto& line : t->log) BQ_LOG_INFO("world", "    {}: {}", t->site.def->id, line);
    std::map<std::string, int> byType;
    for (const auto& p : pois) ++byType[p.stamp->meta.id];
    for (const auto& [id, n] : byType) BQ_LOG_INFO("world", "  {} x {}", n, id);
    BQ_LOG_INFO("server", "wrote {}x{} preview ({} m radius, {} POIs) to {} in {:.1f} s", img.width, img.height, radius,
        pois.size(), out.string(), secondsSince(t0));
    return 0;
}

void ServerApp::recordSeconds(const std::vector<sim::ServerSecond>& seconds)
{
    for (const auto& s : seconds)
    {
        m_peakPlayers = std::max(m_peakPlayers, s.players);
        m_runTime = s.time;
        m_ioMaxMs = std::max(m_ioMaxMs, s.ioMaxMs);
        m_tickMaxMs = std::max(m_tickMaxMs, s.tickMaxMs);
        if (s.players > 0) m_memEnd = platform::processMemoryBytes(); // while playing (an empty server trims its memory)
        if (s.time >= 120.0 && m_memAt2Min == 0) m_memAt2Min = m_memEnd;
        if (m_csv)
            m_csv << std::format("{:.1f},{},{},{:.3f},{:.3f},{:.3f},{:.3f},{:.3f},{:.3f},{},{},{},{},{},{},{},{},{:.1f},{:.2f},{},{},{},{},{:.3f},{:.3f},{},{},{},{}\n", s.time,
                s.players, s.ticks, s.tickAvgMs, s.tickP99Ms, s.tickMaxMs, s.simMs, s.replicationMs, s.streamMs,
                s.wireSent, s.wireReceived, s.datagramsSent, s.datagramsReceived, s.snapshotBytes, s.streamBytes,
                s.columnsLoaded, s.generating, s.avgEntitiesKnown, s.maxOldestUpdate, s.socialBytes, s.goldMade, s.goldSunk,
                s.marketSearches, s.marketSearchMs, s.marketSearchMaxMs, s.marketBytes, s.hiddenPlayers, s.worldBossesUp, s.worldBossFighters);
        m_worldBossRises += s.worldBossRises; // Stage 15 milestone 13
        m_worldBossKills += s.worldBossKills;
        m_worldBossMaxFighters = std::max(m_worldBossMaxFighters, s.worldBossFighters);
        if (s.worldBossesUp > 0 && s.time >= m_warmup) m_worldBossTicks.insert(m_worldBossTicks.end(), s.tickSamples.begin(), s.tickSamples.end());
        // Milestone 13: social traffic over the whole run, the join burst included (rosters, lists, mail).
        if (s.players > 0)
        {
            m_socialBytes += s.socialBytes;
            m_playerSeconds += static_cast<double>(s.players) * s.duration;
            m_socialWorst = std::max(m_socialWorst, static_cast<double>(s.socialBytes) / 1024.0 / s.players);
            m_marketSearches += s.marketSearches; // Stage 13 milestone 13
            m_marketSearchMs += s.marketSearchMs;
            m_marketSearchMaxMs = std::max(m_marketSearchMaxMs, s.marketSearchMaxMs);
            m_marketBytes += s.marketBytes;
            m_marketWorst = std::max(m_marketWorst, static_cast<double>(s.marketBytes) / 1024.0 / s.players);
        }
        if (s.time >= m_warmup && s.players > 0)
        {
            m_steady.push_back(s);
            m_steadyTicks.insert(m_steadyTicks.end(), s.tickSamples.begin(), s.tickSamples.end());
        }
        if (static_cast<u64>(s.time) % 10 == 0)
        {
            const double down = s.players ? (static_cast<double>(s.wireSent) + kUdpIpHeader * static_cast<double>(s.datagramsSent)) / 1024.0 / s.players : 0.0;
            const double up = s.players ? (static_cast<double>(s.wireReceived) + kUdpIpHeader * static_cast<double>(s.datagramsReceived)) / 1024.0 / s.players : 0.0;
            BQ_LOG_INFO("stats", "{:.0f}s: {} players | tick avg {:.2f} p99 {:.2f} max {:.2f} ms (sim {:.2f} repl {:.2f} stream {:.2f}) | "
                                 "per player down {:.1f} up {:.1f} KB/s | {} columns ({} generating) | {:.0f} entities in view",
                s.time, s.players, s.tickAvgMs, s.tickP99Ms, s.tickMaxMs, s.simMs, s.replicationMs, s.streamMs, down, up,
                s.columnsLoaded, s.generating, s.avgEntitiesKnown);
        }
    }
    if (m_csv) m_csv.flush();
}

void ServerApp::writeSummary()
{
    if (m_steady.empty())
    {
        BQ_LOG_INFO("stats", "no steady-state samples (players: peak {}, warm-up {:.0f} s)", m_peakPlayers, m_warmup);
        return;
    }
    std::sort(m_steadyTicks.begin(), m_steadyTicks.end());
    double sum = 0;
    for (double v : m_steadyTicks) sum += v;
    const double tickAvg = m_steadyTicks.empty() ? 0.0 : sum / static_cast<double>(m_steadyTicks.size());
    const double tickP99 = m_steadyTicks.empty() ? 0.0 : m_steadyTicks[std::min(m_steadyTicks.size() - 1, static_cast<size_t>(0.99 * static_cast<double>(m_steadyTicks.size())))];
    const double tickMax = m_steadyTicks.empty() ? 0.0 : m_steadyTicks.back();
    double down = 0, up = 0, downMax = 0, upMax = 0, players = 0, known = 0, oldest = 0;
    double sealDown = 0, sealUp = 0; // what encryption adds, KB/s per player (Stage 16)
    u64 ticks = 0;
    double duration = 0.0;
    double n = 0.0;
    for (const auto& s : m_steady)
    {
        // A second while the crowd is leaving (the end of a run) divides its last packets by a few
        // players; it isn't steady state, so the per-player averages leave it out.
        if (s.players * 2 < m_peakPlayers) continue;
        n += 1.0;
        duration += s.duration;
        const double d = (static_cast<double>(s.wireSent) + kUdpIpHeader * static_cast<double>(s.datagramsSent)) / 1024.0 / s.players;
        const double u = (static_cast<double>(s.wireReceived) + kUdpIpHeader * static_cast<double>(s.datagramsReceived)) / 1024.0 / s.players;
        down += d;
        up += u;
        sealDown += static_cast<double>(s.sealedSent * net::crypto::kSealOverhead) / 1024.0 / s.players;
        sealUp += static_cast<double>(s.sealedReceived * net::crypto::kSealOverhead) / 1024.0 / s.players;
        downMax = std::max(downMax, d);
        upMax = std::max(upMax, u);
        players += s.players;
        known += s.avgEntitiesKnown;
        oldest = std::max(oldest, s.maxOldestUpdate);
        ticks += s.ticks;
    }
    if (n == 0.0) n = 1.0;
    down /= n;
    up /= n;
    sealDown /= n;
    sealUp /= n;
    const auto& t = m_content.config.loadTest;
    const double tickRate = duration > 0.0 ? static_cast<double>(ticks) / duration : 0.0;
    const std::string report = std::format(
        "BlockQuest Stage 2 server summary (steady state: {:.0f} s after {:.0f} s warm-up)\n"
        "players avg {:.1f}, peak {} | tick rate {:.2f} Hz (target {}) | entities in view avg {:.1f} | stalest entity update {:.2f} s\n"
        "{} tick avg {:.2f} ms (target <= {:.1f})\n"
        "{} tick p99 {:.2f} ms (target <= {:.1f}), max {:.2f} ms\n"
        "{} downstream per player avg {:.2f} KB/s (target <= {:.1f}), worst second {:.2f} KB/s\n"
        "{} upstream per player avg {:.2f} KB/s (target <= {:.1f}), worst second {:.2f} KB/s\n"
        "(bandwidth = ENet wire bytes + 28 B UDP/IP header per datagram)\n",
        n, m_warmup, players / n, m_peakPlayers, tickRate, m_tickRate, known / n, oldest, passFail(tickAvg <= t.tickAvgMs), tickAvg,
        t.tickAvgMs, passFail(tickP99 <= t.tickP99Ms), tickP99, t.tickP99Ms, tickMax, passFail(down <= t.downKBps), down, t.downKBps,
        downMax, passFail(up <= t.upKBps), up, t.upKBps, upMax);
    std::string extra = std::format("encryption adds {:.2f} KB/s down ({:.1f}%) and {:.2f} KB/s up ({:.1f}%) per player: {} bytes a packet, counted above\n",
        sealDown, down > 0.0 ? 100.0 * sealDown / down : 0.0, sealUp, up > 0.0 ? 100.0 * sealUp / up : 0.0, net::crypto::kSealOverhead);
    // Stage 6B: the I/O thread never stalls long, memory doesn't creep, and how big the save got.
    {
        // Where the simulation step's time goes, steady state, ms per tick, biggest first.
        std::array<double, sim::kSimPartCount> parts{};
        for (const auto& s : m_steady)
            for (size_t i = 0; i < sim::kSimPartCount; ++i) parts[i] += s.simParts[i] / static_cast<double>(m_steady.size());
        std::vector<size_t> order(sim::kSimPartCount);
        for (size_t i = 0; i < order.size(); ++i) order[i] = i;
        std::sort(order.begin(), order.end(), [&](size_t a, size_t b)
        { return parts[a] > parts[b]; });
        double creatures = 0.0, paths = 0.0;
        for (const auto& s : m_steady)
        {
            creatures += s.creatures / static_cast<double>(m_steady.size());
            paths += s.pathSearches / static_cast<double>(m_steady.size());
        }
        std::string line = std::format("sim split ({:.0f} creatures, {:.1f} path searches a tick; ms per tick):", creatures, paths);
        for (size_t i : order) line += std::format(" {} {:.2f}", sim::kSimPartNames[i], parts[i]);
        extra += line + "\n";
    }
    extra += std::format("{} slowest tick of the run {:.0f} ms, the first and the join burst included (target <= {:.0f})\n",
        passFail(m_tickMaxMs <= t.tickMaxMs), m_tickMaxMs, t.tickMaxMs);
    if (m_playerSeconds > 0.0)
    {
        // Milestone 13: friend lists, company rosters, mailboxes and /who answers, whole run.
        const double social = static_cast<double>(m_socialBytes) / 1024.0 / m_playerSeconds;
        extra += std::format("{} social per player avg {:.3f} KB/s (target <= 1.0), worst second {:.2f} KB/s (target <= 8.0), {:.0f} KB in all\n",
            passFail(social <= 1.0 && m_socialWorst <= 8.0), social, m_socialWorst, static_cast<double>(m_socialBytes) / 1024.0);
    }
    if (m_marketSearches > 0 && m_playerSeconds > 0.0)
    {
        // Stage 13 milestone 13: market searches and what they send, whole run.
        const double avg = m_marketSearchMs / static_cast<double>(m_marketSearches);
        extra += std::format("{} market search avg {:.3f} ms (target <= {:.1f}), slowest {:.2f} ms (target <= {:.1f}), {} searches\n",
            passFail(avg <= kMarketSearchAvgMs && m_marketSearchMaxMs <= kMarketSearchMaxMs), avg, kMarketSearchAvgMs, m_marketSearchMaxMs,
            kMarketSearchMaxMs, m_marketSearches);
        const double market = static_cast<double>(m_marketBytes) / 1024.0 / m_playerSeconds;
        extra += std::format("{} market per player avg {:.3f} KB/s (target <= 1.0), worst second {:.2f} KB/s (target <= 8.0), {:.0f} KB in all\n",
            passFail(market <= 1.0 && m_marketWorst <= 8.0), market, m_marketWorst, static_cast<double>(m_marketBytes) / 1024.0);
    }
    if (m_worldBossRises > 0)
    {
        // Stage 15 milestone 13: the server's tick while a world boss is up, against the same targets.
        std::vector<double> wbTicks = m_worldBossTicks;
        std::sort(wbTicks.begin(), wbTicks.end());
        double wbSum = 0.0;
        for (double v : wbTicks) wbSum += v;
        const double avg = wbTicks.empty() ? 0.0 : wbSum / static_cast<double>(wbTicks.size());
        const double p99 = wbTicks.empty() ? 0.0 : wbTicks[std::min(wbTicks.size() - 1, static_cast<size_t>(0.99 * static_cast<double>(wbTicks.size())))];
        extra += std::format("{} world boss: {} rise(s), {} kill(s), up to {} fighters; tick while up avg {:.2f} ms (target <= {:.1f}), p99 {:.2f} ms (target <= {:.1f}), {:.0f} s up\n",
            passFail(!wbTicks.empty() && avg <= t.tickAvgMs && p99 <= t.tickP99Ms), m_worldBossRises, m_worldBossKills, m_worldBossMaxFighters, avg, t.tickAvgMs, p99,
            t.tickP99Ms, static_cast<double>(wbTicks.size()) / std::max(1.0, static_cast<double>(m_tickRate)));
    }
    if (!m_dataDir.empty()) extra += std::format("{} I/O thread slowest job {:.1f} ms (target <= 250)\n", passFail(m_ioMaxMs <= 250.0), m_ioMaxMs);
    if (m_memAt2Min > 0 && m_runTime >= 180.0)
    {
        const double growth = 100.0 * (static_cast<double>(m_memEnd) - static_cast<double>(m_memAt2Min)) / static_cast<double>(m_memAt2Min);
        extra += std::format("{} memory {:.0f} MB at 2 min, {:.0f} MB at the end ({:+.1f}%, target <= +20%)\n", passFail(growth <= 20.0),
            static_cast<double>(m_memAt2Min) / 1048576.0, static_cast<double>(m_memEnd) / 1048576.0, growth);
    }
    if (!m_dataDir.empty())
    {
        std::error_code ec;
        u64 db = 0, regions = 0, files = 0;
        for (const auto& e : std::filesystem::directory_iterator(m_dataDir, ec))
            if (e.is_regular_file() && e.path().filename().string().starts_with("game.db")) db += e.file_size();
        for (const auto& e : std::filesystem::directory_iterator(m_dataDir / "regions", ec))
            if (e.is_regular_file())
            {
                regions += e.file_size();
                ++files;
            }
        extra += std::format("data folder: game.db {:.0f} KB, regions {:.0f} KB in {} file(s)\n", static_cast<double>(db) / 1024.0,
            static_cast<double>(regions) / 1024.0, files);
    }
    const std::string full = report + extra;
    BQ_LOG_INFO("stats", "\n{}", full);
    if (auto path = m_cli.get("summary-out"))
    {
        std::ofstream f(*path);
        f << full;
    }
}

// A line typed into the server's window (docs/MODERATION.md#the-server-console).
void ServerApp::runConsole(const std::string& line)
{
    const auto r = m_game->runServerCommand(line);
    if (!r.ok) BQ_LOG_WARN("console", "{}", r.message);
    else if (!r.logged) BQ_LOG_INFO("console", "{}", r.message);
    for (const auto& l : r.lines) BQ_LOG_INFO("console", "  {}", l);
}

int ServerApp::run()
{
    BQ_LOG_INFO("server", "BlockQuest dedicated server starting");
    if (!init())
    {
        BQ_LOG_ERROR("server", "startup failed");
        return 1;
    }
    if (m_cli.has("gen-preview")) return writeGenPreview();
    const volatile bool& quit = platform::installShutdownSignalHandler();
    const double dt = 1.0 / m_tickRate;
    const auto start = Clock::now();
    const double runFor = m_cli.getIntOr("run-seconds", 0); // 0 = forever (used by smoke tests)
    std::unique_ptr<ConsoleInput> console;
    if (!m_cli.has("no-console")) console = std::make_unique<ConsoleInput>();
    BQ_LOG_INFO("server", "running at {} Hz ({}Ctrl+C to stop)", m_tickRate, console ? "type help for commands, " : "");

    u64 tickIndex = 0;
    double nextTick = 0.0;
    double lastStatus = 0.0;
    u32 overruns = 0;
    FrameWatch watch({.tag = "server", .what = "tick", .slowMs = kSlowTickMs, .stuckSeconds = 2.0});
    while (!quit)
    {
        double now = secondsSince(start);
        if ((runFor > 0 && now >= runFor) || m_game->shutdownDue()) break;

        watch.beginFrame();
        // Network is serviced every loop so handshakes and input are not quantized to the tick.
        m_game->service(now, tickIndex);

        if (now >= nextTick)
        {
            if (console)
                for (const auto& line : console->take()) runConsole(line);
            m_game->tick(tickIndex++, now);
            recordSeconds(m_game->takeSeconds());
            nextTick += dt;
            if (now - nextTick > dt * 5)
            { // fell far behind: resync instead of spiralling
                ++overruns;
                BQ_LOG_WARN("server", "tick overrun ({:.1f} ms behind), resyncing", (now - nextTick) * 1000.0);
                nextTick = now + dt;
            }
        }
        if (now - lastStatus >= 30.0)
        {
            lastStatus = now;
            BQ_LOG_INFO("server", "status: tick {}, {} player(s), {} overrun(s)", tickIndex, m_game->playerCount(), overruns);
        }
        if (m_master)
        {
            m_master->setOnlinePlayers(static_cast<u32>(m_game->playerCount())); // its token checks go to the GameServer
        }
        watch.endFrame();
        const double sleepFor = nextTick - secondsSince(start);
        if (sleepFor > 0.002) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    BQ_LOG_INFO("server", "shutdown requested after {} ticks ({} overruns)", tickIndex, overruns);
    writeSummary();
    m_game->shutdown(); // first: it holds a pointer to the MasterClient
    if (m_master)
    {
        m_master->shutdown();
        m_master.reset();
    }
    BQ_LOG_INFO("server", "bye");
    return 0;
}

} // namespace bq::server
