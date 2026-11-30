#include "ClientApp.h"

#include "EmbeddedAssets.h"
#include "bq/core/Clock.h"
#include "bq/core/Log.h"

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlgpu3.h>

#include <charconv>

namespace bq::client {
namespace {

const char* buildFlavor() {
#if defined(BQ_SHIPPING)
    return "Release";
#elif defined(BQ_DEBUG)
    return "Debug";
#else
    return "Dev";
#endif
}

// "host:port" or "host"
void parseEndpoint(const std::string& s, std::string& host, u16& port) {
    const auto colon = s.rfind(':');
    if (colon == std::string::npos) { if (!s.empty()) host = s; return; }
    host = s.substr(0, colon);
    unsigned p = port;
    std::from_chars(s.data() + colon + 1, s.data() + s.size(), p);
    port = static_cast<u16>(p);
}

ImVec4 stateColor(net::ConnectionState s) {
    switch (s) {
        case net::ConnectionState::Connected: return {0.4f, 1.0f, 0.4f, 1.0f};
        case net::ConnectionState::Connecting:
        case net::ConnectionState::Handshaking: return {1.0f, 0.9f, 0.3f, 1.0f};
        default: return {1.0f, 0.45f, 0.4f, 1.0f};
    }
}

} // namespace

bool ClientApp::init() {
    BQ_LOG_INFO("client", "BlockQuest client starting ({} build)", buildFlavor());
    if (!vfs::initAssetSystem(m_assets, m_cli, makeEmbeddedSource())) return false;

    std::string err;
    auto content = loadGameContent(m_assets.vfs, &err);
    if (!content) {
        BQ_LOG_ERROR("client", "content load failed: {}", err);
        return false;
    }
    m_content = std::move(*content);

    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS)) {
        BQ_LOG_ERROR("client", "SDL_Init failed: {}", SDL_GetError());
        return false;
    }
    m_sdlReady = true;
    const int w = m_cli.getIntOr("width", 1280), h = m_cli.getIntOr("height", 720);
    m_window = SDL_CreateWindow("BlockQuest", w, h, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!m_window) {
        BQ_LOG_ERROR("client", "SDL_CreateWindow failed: {}", SDL_GetError());
        return false;
    }
#if defined(BQ_DEBUG)
    const bool gpuDebug = !m_cli.has("no-gpu-debug");
#else
    const bool gpuDebug = m_cli.has("gpu-debug");
#endif
    if (!m_renderer.init(m_window, m_assets.vfs, m_cli.getOr("gpu-driver", ""), gpuDebug)) return false;
    SDL_SetWindowTitle(m_window, std::format("BlockQuest [{} | {}]", buildFlavor(), m_renderer.driverName()).c_str());

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr; // no imgui.ini dropped into the working dir
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    ImGui::StyleColorsDark();
    ImGui_ImplSDL3_InitForSDLGPU(m_window);
    ImGui_ImplSDLGPU3_InitInfo ii;
    ii.Device = m_renderer.device();
    ii.ColorTargetFormat = SDL_GetGPUSwapchainTextureFormat(m_renderer.device(), m_window);
    ImGui_ImplSDLGPU3_Init(&ii);
    m_imguiReady = true;

    parseEndpoint(m_cli.getOr("connect", "127.0.0.1"), m_host, m_port);
    if (m_port == net::kDefaultPort) m_port = m_content.config.defaultPort;
    m_playerName = m_cli.getOr("name", std::format("dev{}", SDL_GetTicks() % 1000));
    m_protocolVersion = static_cast<u32>(m_cli.getIntOr("protocol-override", static_cast<int>(net::kProtocolVersion)));
    if (!m_cli.has("no-connect")) connect();
    return true;
}

void ClientApp::connect() {
    net::ClientHello hello;
    hello.protocolVersion = m_protocolVersion;
    hello.contentHash = m_content.contentHash;
    hello.playerName = m_playerName;
    m_net.connect(m_host, m_port, hello);
}

void ClientApp::drawOverlay(float fps) {
    ImGui::SetNextWindowPos({12, 12}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowBgAlpha(0.85f);
    ImGui::Begin("BlockQuest - Stage 0", nullptr, ImGuiWindowFlags_AlwaysAutoResize);

    ImGui::Text("%s build | %s | %.0f FPS (%.2f ms)", buildFlavor(), m_renderer.driverName().c_str(), fps,
                fps > 0 ? 1000.0f / fps : 0.0f);
    ImGui::Text("Debug shader: %s", m_renderer.hasDebugPipeline() ? m_renderer.shaderSource().c_str() : "missing");

    ImGui::SeparatorText("Asset loader");
    ImGui::Text("Mode:   %s", vfs::nameOf(m_assets.mode));
    ImGui::Text("assets: %s (%s)", m_assets.paths.assetsRoot.generic_string().c_str(), m_assets.paths.assetsSource.c_str());
    ImGui::Text("cache:  %s (%s)", m_assets.paths.cacheRoot.generic_string().c_str(), m_assets.paths.cacheSource.c_str());
    ImGui::Text("Content: %zu blocks, %zu items, hash %016llx", m_content.blocks.size(), m_content.items.size(),
                static_cast<unsigned long long>(m_content.contentHash));
    if (ImGui::TreeNode("Mounts")) {
        for (const auto& line : m_assets.vfs.describeMounts()) ImGui::BulletText("%s", line.c_str());
        ImGui::TreePop();
    }

    ImGui::SeparatorText("Network");
    const auto state = m_net.state();
    ImGui::Text("Server: %s:%u   Player: %s", m_host.c_str(), m_port, m_playerName.c_str());
    ImGui::TextColored(stateColor(state), "State: %s", net::nameOf(state));
    if (state == net::ConnectionState::Connected && m_net.welcome()) {
        const auto& w = *m_net.welcome();
        ImGui::Text("Connected (clientId %u) to '%s'", w.clientId, w.serverName.c_str());
        ImGui::Text("Tick rate %u Hz | seed %llu | RTT %u ms", w.tickRate, static_cast<unsigned long long>(w.worldSeed),
                    m_net.roundTripMs());
        if (ImGui::Button("Disconnect")) m_net.disconnect(net::DisconnectReason::ClientQuit);
    } else {
        if (state == net::ConnectionState::Rejected && m_net.rejection())
            ImGui::TextWrapped("Rejected: %s - %s", net::nameOf(m_net.rejection()->reason),
                               m_net.rejection()->message.c_str());
        else if (state == net::ConnectionState::Disconnected || state == net::ConnectionState::Failed)
            ImGui::Text("Last reason: %s", net::nameOf(m_net.lastDisconnectReason()));
        const bool busy = state == net::ConnectionState::Connecting || state == net::ConnectionState::Handshaking;
        ImGui::BeginDisabled(busy);
        if (ImGui::Button("Connect")) connect();
        ImGui::EndDisabled();
    }
    ImGui::End();
}

int ClientApp::run() {
    if (!init()) {
        shutdown();
        return 1;
    }
    // --quit-after N: close automatically (used by run/smoke scripts).
    const double quitAfter = m_cli.getIntOr("quit-after", 0);
    const auto start = Clock::now();
    auto lastFpsSample = start;
    int framesSinceSample = 0;
    float fps = 0.0f;

    bool running = true;
    while (running) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            ImGui_ImplSDL3_ProcessEvent(&ev);
            if (ev.type == SDL_EVENT_QUIT) running = false;
            if (ev.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && ev.window.windowID == SDL_GetWindowID(m_window))
                running = false;
        }
        const double t = secondsSince(start);
        if (quitAfter > 0 && t >= quitAfter) running = false;

        m_net.service(0);

        ++framesSinceSample;
        if (const double dt = secondsSince(lastFpsSample); dt >= 0.5) {
            fps = static_cast<float>(framesSinceSample / dt);
            framesSinceSample = 0;
            lastFpsSample = Clock::now();
        }

        ImGui_ImplSDLGPU3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();
        drawOverlay(fps);
        ImGui::Render();

        if (!m_renderer.renderFrame(t, ImGui::GetDrawData()) && (SDL_GetWindowFlags(m_window) & SDL_WINDOW_MINIMIZED))
            SDL_Delay(16);
    }

    BQ_LOG_INFO("client", "window closed, shutting down");
    shutdown();
    return 0;
}

void ClientApp::shutdown() {
    const auto s = m_net.state();
    if (s == net::ConnectionState::Connected || s == net::ConnectionState::Handshaking)
        m_net.disconnect(net::DisconnectReason::ClientQuit);
    if (m_imguiReady) {
        SDL_WaitForGPUIdle(m_renderer.device());
        ImGui_ImplSDL3_Shutdown();
        ImGui_ImplSDLGPU3_Shutdown();
        ImGui::DestroyContext();
        m_imguiReady = false;
    }
    m_renderer.shutdown();
    if (m_window) { SDL_DestroyWindow(m_window); m_window = nullptr; }
    if (m_sdlReady) { SDL_Quit(); m_sdlReady = false; }
}

} // namespace bq::client
