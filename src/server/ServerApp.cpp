#include "ServerApp.h"

#include "bq/core/Clock.h"
#include "bq/core/Log.h"
#include "bq/core/Platform.h"
#include "bq/worldgen/WorldPreview.h"

#include <map>
#include <thread>

namespace bq::server {

bool ServerApp::init() {
    if (!vfs::initAssetSystem(m_assets, m_cli)) return false;
    BQ_LOG_INFO("server", "asset mode: {}", vfs::nameOf(m_assets.mode));

    std::string err;
    auto content = loadGameContent(m_assets.vfs, &err);
    if (!content) {
        BQ_LOG_ERROR("server", "content load failed: {}", err);
        return false;
    }
    m_content = std::move(*content);

    // Deterministic world: the seed comes from game.json unless overridden with --seed.
    m_worldSeed = m_cli.has("seed") ? std::stoull(m_cli.getOr("seed", "0")) : m_content.config.worldSeed;
    m_world = std::make_unique<WorldGenerator>(m_worldSeed, m_content.worldgen, m_content.blockRegistry, m_content.stamps);
    {
        const auto t0 = Clock::now();
        const auto pois = placementsAround(*m_world, 0, 0, 1024);
        BQ_LOG_INFO("world", "seed {}: {} POIs within 1 km of spawn, digest {:016x} ({:.0f} ms)", m_worldSeed, pois.size(),
                    placementDigest(pois), secondsSince(t0) * 1000.0);
        for (const auto& p : pois) BQ_LOG_DEBUG("world", "  {}", describePlacement(p));
    }
    if (m_cli.has("gen-preview")) return true; // no networking needed for the preview

    m_lua = std::make_unique<script::LuaState>();
    if (auto e = m_lua->runFile(m_assets.vfs, "assets:/scripts/hello.lua"))
        BQ_LOG_WARN("server", "lua: {}", *e);

    const auto& cfg = m_content.config;
    m_tickRate = static_cast<u32>(m_cli.getIntOr("tick-rate", static_cast<int>(cfg.tickRate)));
    if (m_tickRate == 0) m_tickRate = 20;

    net::ServerHostConfig hc;
    hc.port = static_cast<u16>(m_cli.getIntOr("port", cfg.defaultPort));
    hc.maxPlayers = static_cast<u32>(m_cli.getIntOr("max-players", static_cast<int>(cfg.maxPlayers)));
    hc.protocolVersion = net::kProtocolVersion;
    hc.contentHash = m_content.contentHash;
    hc.tickRate = m_tickRate;
    hc.worldSeed = m_worldSeed;
    hc.serverName = m_cli.getOr("name", cfg.name + " Dev Server");
    // --bind 127.0.0.1 keeps local dev runs off the network (and avoids firewall prompts).
    hc.bindLoopbackOnly = m_cli.getOr("bind", "") == "127.0.0.1";

    m_host.onClientJoined = [this](const net::ConnectedClient& c) {
        const Entity e = m_registry.create();
        m_registry.emplace<PlayerTag>(e, c.clientId);
        m_registry.emplace<Transform>(e);
    };
    m_host.onClientLeft = [this](const net::ConnectedClient& c, net::DisconnectReason) {
        auto view = m_registry.view<PlayerTag>();
        for (auto e : view)
            if (view.get<PlayerTag>(e).clientId == c.clientId) { m_registry.destroy(e); break; }
    };
    return m_host.start(hc);
}

void ServerApp::tick(u64 /*tickIndex*/, double /*now*/) {
    // Stage 0: no simulation yet. Stage 2 adds movement, AOI and replication here.
}

int ServerApp::writeGenPreview() {
    const i32 radius = m_cli.getIntOr("radius", 1024);
    const i32 mpp = m_cli.getIntOr("preview-scale", 2);
    const auto t0 = Clock::now();
    const auto img = renderWorldPreview(*m_world, 0, 0, radius, mpp);
    std::string name = m_cli.getOr("gen-preview", "");
    if (name.empty()) name = "world_preview.png";
    const auto out = m_assets.paths.cacheRoot / "debug" / name;
    const bool ok = out.extension() == ".ppm" ? writePpm(img, out) : writePng(img, out);
    if (!ok) {
        BQ_LOG_ERROR("server", "could not write {}", out.string());
        return 1;
    }
    const auto pois = placementsAround(*m_world, 0, 0, radius);
    std::map<std::string, int> byType;
    for (const auto& p : pois) ++byType[p.stamp->meta.id];
    for (const auto& [id, n] : byType) BQ_LOG_INFO("world", "  {} x {}", n, id);
    BQ_LOG_INFO("server", "wrote {}x{} preview ({} m radius, {} POIs) to {} in {:.1f} s", img.width, img.height, radius,
                pois.size(), out.string(), secondsSince(t0));
    return 0;
}

int ServerApp::run() {
    BQ_LOG_INFO("server", "BlockQuest dedicated server starting");
    if (!init()) {
        BQ_LOG_ERROR("server", "startup failed");
        return 1;
    }
    if (m_cli.has("gen-preview")) return writeGenPreview();
    const volatile bool& quit = platform::installShutdownSignalHandler();
    const double dt = 1.0 / m_tickRate;
    const auto start = Clock::now();
    const double runFor = m_cli.getIntOr("run-seconds", 0); // 0 = forever (used by smoke tests)
    BQ_LOG_INFO("server", "running at {} Hz (Ctrl+C to stop)", m_tickRate);

    u64 tickIndex = 0;
    double nextTick = 0.0;
    double lastStatus = 0.0;
    u32 overruns = 0;
    while (!quit) {
        double now = secondsSince(start);
        if (runFor > 0 && now >= runFor) break;

        // Network is serviced every loop so handshakes are not quantized to the tick.
        m_host.service(now, tickIndex, 0);

        if (now >= nextTick) {
            tick(tickIndex++, now);
            nextTick += dt;
            if (now - nextTick > dt * 5) { // fell far behind: resync instead of spiralling
                ++overruns;
                BQ_LOG_WARN("server", "tick overrun ({:.1f} ms behind), resyncing", (now - nextTick) * 1000.0);
                nextTick = now + dt;
            }
        }
        if (now - lastStatus >= 30.0) {
            lastStatus = now;
            BQ_LOG_INFO("server", "status: tick {}, {} player(s), {} overrun(s)", tickIndex,
                        m_host.activeClientCount(), overruns);
        }
        const double sleepFor = nextTick - secondsSince(start);
        if (sleepFor > 0.002) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    BQ_LOG_INFO("server", "shutdown requested after {} ticks", tickIndex);
    m_host.shutdown();
    BQ_LOG_INFO("server", "bye");
    return 0;
}

} // namespace bq::server
