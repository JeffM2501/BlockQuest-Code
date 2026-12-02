// BlockQuest load-test harness: N simulated players over real ENet (docs/LOAD_TESTING.md).
//
//   Bots --count 128 [--connect 127.0.0.1:27015] [--seconds 120] [--hub-share 0.5]
//        [--spread 600] [--hub-radius 60] [--stream-radius 6] [--join-rate 32] [--summary-out FILE]
//
// The server must run with --allow-debug-spawn so bots can choose where they appear.
#include "bq/core/Clock.h"
#include "bq/core/CommandLine.h"
#include "bq/core/Log.h"
#include "bq/core/Platform.h"
#include "bq/game/GameContent.h"
#include "bq/sim/BotClient.h"
#include "bq/sim/NodeIndex.h"
#include "bq/vfs/AssetSystem.h"

#include <algorithm>
#include <charconv>
#include <set>
#include <cmath>
#include <fstream>
#include <memory>
#include <random>
#include <thread>

using namespace bq;

int main(int argc, char** argv) {
    CommandLine cli(argc, argv);
    if (cli.getOr("log", "") == "debug") log::setMinLevel(log::Level::Debug);
    else log::setMinLevel(log::Level::Warn); // 128 bots would drown the console in connect logs

    vfs::AssetSystem assets;
    if (!vfs::initAssetSystem(assets, cli)) return 1;
    std::string err;
    auto content = loadGameContent(assets.vfs, &err);
    if (!content) {
        std::fprintf(stderr, "content load failed: %s\n", err.c_str());
        return 1;
    }

    const int count = std::clamp(cli.getIntOr("count", 16), 1, 512);
    const double seconds = cli.getIntOr("seconds", 60);
    const float hubShare = std::clamp(std::stof(cli.getOr("hub-share", "0.5")), 0.0f, 1.0f);
    const float spread = static_cast<float>(cli.getIntOr("spread", 600));
    const float hubRadius = static_cast<float>(cli.getIntOr("hub-radius", 60));
    const u8 streamRadius = static_cast<u8>(std::clamp(cli.getIntOr("stream-radius", 6), 2, 24));
    const double joinRate = std::max(1, cli.getIntOr("join-rate", 32)); // bots per second
    std::string host = "127.0.0.1";
    u16 port = content->config.defaultPort;
    if (auto c = cli.get("connect")) {
        const auto colon = c->rfind(':');
        host = c->substr(0, colon);
        if (colon != std::string::npos) {
            unsigned p = port;
            std::from_chars(c->data() + colon + 1, c->data() + c->size(), p);
            port = static_cast<u16>(p);
        }
    }

    // --gather: bots walk to nearby resource nodes and gather them (exercises actions, gather
    // timers, BlockUpdate fan-out and regrow under load).
    std::unique_ptr<sim::NodeIndex> nodes;
    if (cli.has("gather")) nodes = std::make_unique<sim::NodeIndex>(*content);

    std::mt19937 rng(static_cast<u32>(cli.getIntOr("seed", 7)));
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    std::vector<std::unique_ptr<sim::BotClient>> bots;
    const int hubCount = static_cast<int>(std::lround(static_cast<float>(count) * hubShare));
    for (int i = 0; i < count; ++i) {
        sim::BotConfig b;
        b.host = host;
        b.port = port;
        b.name = std::format("bot{:03}", i + 1);
        b.contentHash = content->contentHash;
        b.streamRadius = streamRadius;
        b.hub = i < hubCount;
        b.hubRadius = hubRadius;
        b.spread = spread;
        b.seed = static_cast<u32>(i * 7919 + 13);
        const float a = unit(rng) * 6.2831853f;
        const float r = std::sqrt(unit(rng)) * (b.hub ? hubRadius : spread);
        b.spawn = {std::cos(a) * r, std::sin(a) * r};
        b.nodes = nodes.get();
        b.combat = cli.has("combat") || cli.has("dungeon");
        // --dungeon (Stage 5): every other bot heads for the dev portal (server --dungeon-portal) and
        // fights in the instance its group gets.
        if (cli.has("dungeon") && i % 2 == 0) b.portal = glm::vec3(-7.5f, 0.0f, 8.5f);
        bots.push_back(std::make_unique<sim::BotClient>(b));
    }
    std::printf("Bots: %d (%d hub, %d explorers) -> %s:%u for %.0f s, stream radius %u, joining %.0f/s%s\n", count, hubCount,
                count - hubCount, host.c_str(), port, seconds, streamRadius, joinRate, nodes ? ", gathering" : cli.has("combat") ? ", fighting" : "");

    const volatile bool& quit = platform::installShutdownSignalHandler();
    const auto start = Clock::now();
    int started = 0;
    double lastReport = 0.0;
    double frameMaxMs = 0.0;
    while (!quit) {
        const auto frameStart = Clock::now();
        const double now = secondsSince(start);
        if (now >= seconds) break;
        while (started < count && now * joinRate >= started) {
            if (!bots[static_cast<size_t>(started)]->start()) std::fprintf(stderr, "bot %d failed to start\n", started + 1);
            ++started;
        }
        for (int i = 0; i < started; ++i) bots[static_cast<size_t>(i)]->update(now);

        if (now - lastReport >= 10.0) {
            lastReport = now;
            int connected = 0;
            size_t known = 0;
            for (const auto& b : bots) {
                connected += b->connected() ? 1 : 0;
                known += b->knownEntities();
            }
            std::printf("[%5.0fs] %d/%d connected, avg %.1f entities in view, harness frame max %.1f ms\n", now, connected, count,
                        connected ? static_cast<double>(known) / connected : 0.0, frameMaxMs);
            std::fflush(stdout);
            frameMaxMs = 0.0;
        }
        frameMaxMs = std::max(frameMaxMs, secondsSince(frameStart) * 1000.0);
        // ~250 Hz service loop: input is produced on a 60 Hz clock inside each bot.
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }

    // Collect stats before disconnecting (wire totals live in each bot's ENet host).
    sim::BotStats total;
    int connected = 0, failed = 0;
    double down = 0, up = 0, seconds_ = 0;
    size_t maxKnown = 0;
    for (auto& b : bots) {
        const auto s = b->stats();
        if (b->connected()) ++connected;
        else ++failed;
        if (s.connectedSeconds > 1.0) {
            down += (static_cast<double>(s.wireReceived) + 28.0 * static_cast<double>(s.datagramsReceived)) / 1024.0 / s.connectedSeconds;
            up += (static_cast<double>(s.wireSent) + 28.0 * static_cast<double>(s.datagramsSent)) / 1024.0 / s.connectedSeconds;
            seconds_ += s.connectedSeconds;
        }
        total.snapshots += s.snapshots;
        total.entityUpdates += s.entityUpdates;
        total.spawns += s.spawns;
        total.generateTokens += s.generateTokens;
        total.hashInfos += s.hashInfos;
        total.chunkDatas += s.chunkDatas;
        total.badChunks += s.badChunks;
        total.unloadedColumns += s.unloadedColumns;
        total.corrections += s.corrections;
        total.commands += s.commands;
        total.distanceWalked += s.distanceWalked;
        total.gathersStarted += s.gathersStarted;
        total.gathersDone += s.gathersDone;
        total.gathersCancelled += s.gathersCancelled;
        total.blockUpdates += s.blockUpdates;
        total.actionFailures += s.actionFailures;
        total.casts += s.casts;
        total.castsRejected += s.castsRejected;
        total.hitsDealt += s.hitsDealt;
        total.hitsTaken += s.hitsTaken;
        total.deaths += s.deaths;
        maxKnown = std::max(maxKnown, s.maxKnown);
    }
    std::set<u32> instances;
    int inDungeons = 0;
    for (auto& b : bots)
        if (b->realm() != 0) {
            ++inDungeons;
            instances.insert(b->realm());
        }
    for (auto& b : bots) b->stop();

    const double n = std::max(1, connected);
    const std::string report = std::format(
        "BlockQuest bots summary\n"
        "bots {} connected at the end, {} not connected | avg session {:.0f} s\n"
        "per bot (whole session incl. join burst): down {:.2f} KB/s, up {:.2f} KB/s (wire + UDP/IP headers)\n"
        "snapshots/s per bot {:.1f} | entity updates per snapshot {:.1f} | max entities in view {} | spawns {}\n"
        "chunk stream: {} generate tokens, {} hash infos, {} chunk datas ({} bad), {} columns unloaded\n"
        "walked {:.0f} m total ({:.1f} m/bot), {} input commands, {} server corrections\n"
        "gathering: {} started, {} done, {} cancelled, {} failed actions | {} block updates received\n"
        "combat: {} casts ({} rejected), {} hits dealt, {} hits taken, {} deaths\n"
        "dungeons: {} bots in {} instances at the end\n",
        connected, failed, seconds_ / n, down / n, up / n,
        seconds_ > 0 ? static_cast<double>(total.snapshots) / seconds_ : 0.0,
        total.snapshots ? static_cast<double>(total.entityUpdates) / static_cast<double>(total.snapshots) : 0.0, maxKnown,
        total.spawns, total.generateTokens, total.hashInfos, total.chunkDatas, total.badChunks, total.unloadedColumns,
        total.distanceWalked, total.distanceWalked / n, total.commands, total.corrections, total.gathersStarted, total.gathersDone,
        total.gathersCancelled, total.actionFailures, total.blockUpdates, total.casts, total.castsRejected, total.hitsDealt,
        total.hitsTaken, total.deaths, inDungeons, instances.size());
    std::printf("%s", report.c_str());
    if (auto path = cli.get("summary-out")) std::ofstream(*path) << report;
    return failed > 0 ? 2 : 0;
}
