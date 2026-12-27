#pragma once
#include "bq/core/CommandLine.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/net/MasterClient.h"
#include "bq/sim/GameServer.h"
#include "bq/vfs/AssetSystem.h"
#include "bq/worldgen/WorldGenerator.h"

#include <fstream>
#include <memory>
#include <vector>

namespace bq::server
{

// Headless dedicated server: fixed-rate tick loop (20 Hz default) around sim::GameServer.
class ServerApp
{
public:
    explicit ServerApp(CommandLine cli) : m_cli(std::move(cli)) {}
    int run();

private:
    bool init();
    // --gen-preview <file>: writes a top-down map of the world into cache/debug/ and exits.
    int writeGenPreview();
    void recordSeconds(const std::vector<sim::ServerSecond>& seconds);
    void writeSummary();
    void runConsole(const std::string& line); // Stage 16 milestone 10

    CommandLine m_cli;
    vfs::AssetSystem m_assets;
    GameContent m_content;
    u64 m_worldSeed = 0;
    std::unique_ptr<JobSystem> m_jobs;
    std::unique_ptr<sim::GameServer> m_game;
    std::unique_ptr<net::MasterClient> m_master;
    std::unique_ptr<WorldGenerator> m_previewGen;
    u32 m_tickRate = 20;

    // Metrics.
    std::ofstream m_csv;
    double m_warmup = 15.0;
    std::vector<sim::ServerSecond> m_steady;
    std::vector<double> m_steadyTicks;
    u32 m_peakPlayers = 0;
    // Stage 6B load gate: leak guard (memory at 2 min vs the end), the I/O thread, the data folder.
    u64 m_memAt2Min = 0, m_memEnd = 0;
    double m_ioMaxMs = 0.0, m_runTime = 0.0;
    double m_tickMaxMs = 0.0; // of the whole run, joining included (Stage 17)
    u64 m_socialBytes = 0; // milestone 13: social traffic, the whole run
    double m_playerSeconds = 0.0, m_socialWorst = 0.0;
    // Stage 13 milestone 13: market searches over the whole run, their time and MarketState bytes.
    u64 m_marketSearches = 0, m_marketBytes = 0;
    double m_marketSearchMs = 0.0, m_marketSearchMaxMs = 0.0, m_marketWorst = 0.0;
    // Stage 15 milestone 13: world bosses over the whole run; tick times while one is up, after the warm-up.
    u32 m_worldBossRises = 0, m_worldBossKills = 0, m_worldBossMaxFighters = 0;
    std::vector<double> m_worldBossTicks;
    std::filesystem::path m_dataDir;
};

} // namespace bq::server
