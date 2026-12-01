#pragma once
#include "bq/core/CommandLine.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/net/ClientConnection.h"
#include "bq/physics/CharacterController.h"
#include "bq/sim/Interpolation.h"
#include "bq/sim/Prediction.h"
#include "bq/vfs/AssetSystem.h"
#include "bq/worldgen/StampPlacer.h"
#include "gpu/Renderer.h"
#include "world/ClientWorld.h"

#include <array>
#include <memory>
#include <optional>

struct SDL_Window;
union SDL_Event;

namespace bq::client {

class ClientApp {
public:
    explicit ClientApp(CommandLine cli) : m_cli(std::move(cli)) {}
    int run();

private:
    bool init();
    void shutdown();
    void connect();
    void startWorld(u64 seed);
    void spawnAt(float x, float z);
    void teleportToPoi(int direction);

    void handleEvent(const SDL_Event& ev, bool& running);
    void setMouseCaptured(bool captured);
    void updatePlayer(float dt);
    void updateBench(float dt);
    FrameView buildFrameView(float time);
    std::vector<GpuPointLight> gatherLights(const glm::vec3& eye, float time) const;
    void drawOverlay(float frameMs);
    void finishBench();

    glm::vec3 eyePosition() const;
    glm::vec3 viewForward() const;

    // Online session (ClientNet.cpp).
    bool online() const;
    void beginOnlineSession();
    void endOnlineSession();
    void handleNetMessages(double now);
    void updateOnlinePlayer(float dt, double now);
    void buildAvatars(FrameView& view, double now);
    void drawNameTags(const FrameView& view);
    void drawNetworkPanel();

    CommandLine m_cli;
    vfs::AssetSystem m_assets;
    GameContent m_content;
    SDL_Window* m_window = nullptr;
    Renderer m_renderer;
    net::ClientConnection m_net;
    bool m_imguiReady = false;
    bool m_sdlReady = false;

    // World (the job system must outlive the world that submits to it).
    std::unique_ptr<JobSystem> m_jobs;
    std::unique_ptr<ClientWorld> m_world;

    // Player / camera.
    CharacterState m_player;
    CharacterState m_playerPrev;
    CharacterParams m_params;
    float m_yaw = 0.0f, m_pitch = -0.15f;
    float m_physicsAccum = 0.0f;
    bool m_mouseCaptured = false;
    bool m_spawned = false;
    bool m_showOverlay = true;
    std::vector<PlacedStamp> m_pois;
    int m_poiIndex = -1;

    // Settings.
    float m_sunElevation = 0.85f; // radians above the horizon
    float m_sunAzimuth = 0.6f;
    bool m_wireframe = false;
    float m_fov = 70.0f;

    // Frame timing.
    std::array<float, 240> m_frameMs{};
    size_t m_frameIndex = 0;
    float m_fps = 0.0f;

    // Benchmark (--bench seconds): fly a fixed route over POIs and record frame times.
    struct Bench {
        bool active = false;
        bool observe = false; // --bench-observe: orbit the bot crowd at the hub while connected
        float orbit = 0.0f;
        double avatarSum = 0.0;
        u32 minPlayers = 32;
        float duration = 60.0f;
        float elapsed = 0.0f;
        float warmup = 0.0f;
        bool recording = false;
        std::vector<glm::vec3> route;
        size_t leg = 0;
        std::vector<float> samples;
    } m_bench;

    std::string m_host = "127.0.0.1";
    u16 m_port = net::kDefaultPort;
    std::string m_playerName;
    u32 m_protocolVersion = net::kProtocolVersion;
    bool m_quitRequested = false;

    // Online session state.
    bool m_online = false;
    sim::Predictor m_predictor;
    sim::EntityInterpolator m_remotes;
    bool m_wantFly = false;
    double m_inputClock = -1.0;
    u32 m_sinceSend = 0;
    u32 m_lastSnapshotEntities = 0;
    struct NetRates {
        double since = 0.0;
        u64 lastIn = 0, lastOut = 0;
        u32 snapshots = 0;
        float inKBps = 0.0f, outKBps = 0.0f, snapshotRate = 0.0f;
    } m_netRates;
    std::optional<glm::vec3> m_cameraOverride; // bench observer camera
};

} // namespace bq::client
