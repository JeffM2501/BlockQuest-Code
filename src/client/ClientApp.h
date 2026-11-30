#pragma once
#include "bq/core/CommandLine.h"
#include "bq/game/GameContent.h"
#include "bq/net/ClientConnection.h"
#include "bq/vfs/AssetSystem.h"
#include "gpu/Renderer.h"

struct SDL_Window;

namespace bq::client {

class ClientApp {
public:
    explicit ClientApp(CommandLine cli) : m_cli(std::move(cli)) {}
    int run();

private:
    bool init();
    void shutdown();
    void connect();
    void drawOverlay(float fps);

    CommandLine m_cli;
    vfs::AssetSystem m_assets;
    GameContent m_content;
    SDL_Window* m_window = nullptr;
    Renderer m_renderer;
    net::ClientConnection m_net;
    bool m_imguiReady = false;
    bool m_sdlReady = false;

    std::string m_host = "127.0.0.1";
    u16 m_port = net::kDefaultPort;
    std::string m_playerName;
    u32 m_protocolVersion = net::kProtocolVersion;
};

} // namespace bq::client
