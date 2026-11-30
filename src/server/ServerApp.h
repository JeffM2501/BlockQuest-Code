#pragma once
#include "bq/core/CommandLine.h"
#include "bq/game/GameContent.h"
#include "bq/net/ServerHost.h"
#include "bq/schema/Entity.h"
#include "bq/script/LuaState.h"
#include "bq/vfs/AssetSystem.h"
#include "bq/worldgen/WorldGenerator.h"

#include <memory>

namespace bq::server {

// Headless dedicated server: fixed-rate tick loop (20 Hz default) around the ServerHost.
class ServerApp {
public:
    explicit ServerApp(CommandLine cli) : m_cli(std::move(cli)) {}
    int run();

private:
    bool init();
    void tick(u64 tickIndex, double now);
    // --gen-preview <file.ppm>: writes a top-down map of the world into cache/debug/ and exits.
    int writeGenPreview();

    CommandLine m_cli;
    vfs::AssetSystem m_assets;
    GameContent m_content;
    u64 m_worldSeed = 0;
    std::unique_ptr<WorldGenerator> m_world;
    std::unique_ptr<script::LuaState> m_lua;
    net::ServerHost m_host;
    Registry m_registry;
    u32 m_tickRate = 20;
};

} // namespace bq::server
