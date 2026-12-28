#pragma once
// SDL_GPU renderer (Stage 1): sky pass, voxel chunk meshes (one vertex/index buffer pair per
// chunk, frustum-culled, front-to-back), material palette + point lights in storage buffers, and
// the ImGui overlay pass. Reversed-Z depth (D32F, clear 0, GREATER). The world is drawn in linear
// light into an HDR target; a colour grade pass tonemaps it into the window
// (docs/RENDERING_GRADE.md), and the overlay draws on top of that.
#include "bq/mesh/ChunkMesher.h"
#include "bq/model/ModelDraw.h"
#include "bq/model/TextureCompositor.h"
#include "bq/render/AtlasPacker.h"
#include "bq/render/ColorGrade.h"
#include "bq/world/BlockRegistry.h"
#include "bq/world/WorldCoords.h"
#include "bq/ui/Ui.h"
#include "bq/vfx/ParticleAtlas.h"
#include "bq/vfx/ParticleSystem.h"

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

#include <string>
#include <unordered_map>
#include <vector>

struct SDL_Window;
struct SDL_GPUDevice;
struct SDL_GPUGraphicsPipeline;
struct SDL_GPUShader;
struct SDL_GPUBuffer;
struct SDL_GPUTexture;
struct SDL_GPUTransferBuffer;
struct SDL_GPUSampler;
struct SDL_GPUCommandBuffer;
struct ImDrawData;
struct ImDrawList;
struct ImDrawCmd;

namespace bq::vfs
{
class Vfs;
}

namespace bq::client
{

class WorldMarks;

inline constexpr u32 kMaxPointLights = 64;
inline constexpr u32 kMaxAvatarInstances = 6144; // body + gear boxes for ~200 equipped players
inline constexpr u32 kMaxModelInstances = 16384; // primitives per frame (Stage 7 models)
// Texture rects per frame: every primitive may be textured, and each textured one takes a rect per
// face. Any fewer and a busy town runs out: whatever is added last draws without its textures.
inline constexpr u32 kMaxModelFaceRects = kMaxModelInstances * static_cast<u32>(model::kFaceCount);
inline constexpr u32 kMaxParticleInstances = vfx::kMaxParticles; // docs/VFX.md

// One box of a remote-player avatar (instanced, see shaders/entity.*.hlsl).
struct AvatarInstance
{
    float posYaw[4];  // entity feet position, yaw (radians)
    float offset[4];  // part centre in entity space
    float size[4];    // part size
    float color[4];   // sRGB colour; alpha > 1.5 = hover highlight (FrameView::highlightColor)
};

struct GpuPointLight
{
    float posRadius[4];
    float colorIntensity[4];
};

// One face of a town signpost (docs/TOWNS.md, "Signposts"): a quad centre +- right +- up showing
// a texture from Renderer::createSignTexture. right and up are half extents; the quad faces
// cross(right, up) and is culled from behind.
struct SignDraw
{
    glm::vec3 centre{0.0f};
    glm::vec3 right{1.0f, 0.0f, 0.0f};
    glm::vec3 up{0.0f, 1.0f, 0.0f};
    u32 texture = 0;
};

struct SubView
{
    glm::vec4 rect{0.0f}; // window pixels (x, y, w, h)
    glm::mat4 viewProj{1.0f};
    glm::mat4 skyInvViewProj{1.0f};
    glm::vec3 cameraPos{0.0f};
};

struct FrameView
{
    glm::mat4 viewProj{1.0f};
    glm::mat4 skyInvViewProj{1.0f}; // inverse(proj * rotation-only view)
    glm::vec3 cameraPos{0.0f};
    glm::vec3 sunDir{0.0f, 1.0f, 0.0f};
    float sunIntensity = 2.6f;
    glm::vec3 sunColor{1.0f, 0.93f, 0.82f};
    glm::vec3 skyAmbient{0.42f, 0.52f, 0.68f};
    glm::vec3 groundAmbient{0.20f, 0.17f, 0.14f};
    glm::vec3 zenith{0.18f, 0.36f, 0.75f};
    glm::vec3 horizon{0.62f, 0.74f, 0.88f};
    float caveAmbient = 0.08f; // ambient floor where the sky is not visible
    // Faint light in caves, the same day and night, so their shape reads without a torch
    // (docs/WORLD_ENGINE.md, Lighting). Linear RGB, cool grey.
    glm::vec3 caveLight{0.05f, 0.055f, 0.07f};
    float plantFade = 0.0f;    // > 0: plants (cross sprites) closer than this fade out (third-person camera)
    float fogStart = 200.0f, fogEnd = 380.0f;
    float time = 0.0f;
    bool wireframe = false;
    bool underwater = false; // camera eye in water: the water surface is drawn as seen from below
    // Hover highlight (docs/GAME_UI.md): a glow added to the block at highlightCell (when
    // highlightBlock), to avatar boxes with alpha > 1.5 and to model parts with
    // model::kTexFlagHighlight. Linear RGB, pulse included; black = no glow.
    bool highlightBlock = false;
    glm::ivec3 highlightCell{0};
    glm::vec3 highlightColor{0.0f};
    // The gather node being harvested (when jiggleBlock): its full-cube faces are drawn scaled by
    // jiggleScale (every axis >= 1) about the cell's centre. Only faces of `jiggleMaterial` move.
    bool jiggleBlock = false;
    glm::ivec3 jiggleCell{0};
    glm::vec3 jiggleScale{1.0f};
    u32 jiggleMaterial = 0;
    std::vector<GpuPointLight> lights; // at most kMaxPointLights, nearest first
    std::vector<AvatarInstance> avatars;
    const model::ModelDrawList* models = nullptr; // primitive models (Stage 7), drawn after the avatars
    const vfx::ParticleDrawList* particles = nullptr; // drawn last, after water (docs/VFX.md)
    const std::vector<SignDraw>* signs = nullptr;       // signpost faces, drawn with the opaque world
    // Quest marks, target and telegraph rings (WorldMarks.h): drawn after the colour grade, under
    // the overlay, depth-tested against the world.
    const WorldMarks* marks = nullptr;
    std::vector<SubView> subViews; // when non-empty, renders the world once per sub-view into its rect
};

// One vertex of a world mark (shaders/mark.vert.hlsl): pixel position and depth, UV in ImGui's
// font texture, IM_COL32 colour.
struct MarkVertex
{
    float pos[3];
    float uv[2];
    u32 color;
};

struct RenderStats
{
    u32 meshes = 0;
    u32 arenaPages = 0; // mesh arena pages of kArenaPageBytes (32 MB) each, reserved whether full or not
    u32 drawn = 0;
    u32 culled = 0;
    u64 triangles = 0;      // chunk + water triangles drawn this frame
    u64 sceneTriangles = 0; // all world-pass triangles (chunks, water, avatars, models, signs, particles)
    u64 gpuBytes = 0;
    u32 uploadsLastFrame = 0;
    u32 avatars = 0;
    u32 modelParts = 0;
    u32 particles = 0;
    double uploadMs = 0.0, acquireMs = 0.0, submitMs = 0.0; // CPU time of the last frame's phases
};

class Renderer
{
public:
    // preferredDriver: "" (SDL default order), "direct3d12" or "vulkan".
    bool init(SDL_Window* window, const vfs::Vfs& vfs, const std::string& preferredDriver, bool debugLayer,
        const BlockRegistry& blocks, bool vsync);
    void shutdown();

    // Switches the swapchain between vsync and uncapped (immediate, else mailbox) at runtime.
    bool setVsync(bool vsync);
    bool vsync() const { return m_vsync; }
    const char* presentMode() const { return m_presentMode; }

    // Block texture atlas + (material, face) lookup. Can be called again at runtime (hot reload):
    // the old texture is released once the GPU is done with it; meshes are untouched.
    bool setAtlas(const AtlasLayout& atlas, const std::vector<AtlasLookupEntry>& lookup);
    i32 maxTextureSize() const { return 8192; }
    u32 atlasVersion() const { return m_atlasVersion; }
    // Face textures of primitive models (Stage 7); replaces the previous atlas.
    bool setModelAtlas(const model::ModelAtlas& atlas);
    u32 modelAtlasVersion() const { return m_modelAtlasVersion; }
    // Partial sub-rect uploads into the persistent runtime composite atlas (layered character/mob faces).
    bool uploadCompositeSlots(std::span<const model::DirtyCompositeSlot> dirty);
    // Particle sprites (docs/VFX.md); replaces the previous atlas. Before the first call a white
    // texture is bound and every particle draws the procedural soft dot.
    bool setParticleAtlas(const vfx::ParticleAtlas& atlas);
    // Signpost textures (docs/TOWNS.md, "Signposts"): uploads a w x h RGBA8 sRGB image, with mips
    // made from it, and returns its id for SignDraw::texture (0 on failure). Each is uploaded once
    // and drawn every frame until released; shutdown() releases any left.
    u32 createSignTexture(const u8* rgba, i32 w, i32 h);
    void releaseSignTexture(u32 id);

    void uploadMesh(ChunkCoord coord, const ChunkMesh& mesh); // queued, uploaded at the next frame
    void removeColumn(ColumnCoord column);
    void clearMeshes();

    // Returns false if the swapchain was unavailable (minimised window) - not an error.
    // `ui` (the game UI, Stage 6B) is drawn over the world and ImGui's background layer, and under
    // ImGui's windows (dev tools).
    bool renderFrame(const FrameView& view, ImDrawData* imgui, const ui::DrawList* ui = nullptr, const ui::Atlas* uiAtlas = nullptr);
    // The next rendered frame is also written to `pngPath` (drawn offscreen, then shown as usual).
    // For --screenshot in tools and tests; waits for the GPU, so not for every frame.
    void captureNextFrame(std::string pngPath) { m_capturePath = std::move(pngPath); }
    // Final colour grade (assets:/render/grading.json); takes effect from the next frame.
    void setColorGrade(const ColorGrade& grade) { m_grade = grade; }
    // Reads and applies assets:/render/grading.json. A missing file keeps the defaults; a bad one
    // is logged and keeps the current grade. Returns false only for a bad file.
    bool loadColorGrade(const vfs::Vfs& vfs);
    const ColorGrade& colorGrade() const { return m_grade; }
    // The player's brightness (1 = as graded): multiplies the grade's gamma.
    void setBrightness(float b) { m_brightness = b; }
    // Call between ImGui::NewFrame() and ImGui::Render(), after the world markers: the game UI is
    // then drawn at the end of ImGui's background layer, so name tags and target rings stay under
    // the game's windows while ImGui's own windows (dev tools) stay on top.
    void drawUiAfterImguiBackground();

    SDL_GPUDevice* device() const { return m_device; }
    SDL_Window* window() const { return m_window; }
    const std::string& driverName() const { return m_driver; }
    const std::string& deviceName() const { return m_deviceName; } // the GPU, e.g. "NVIDIA GeForce RTX 4070"; may be empty
    const std::string& shaderSource() const { return m_shaderSource; }
    const RenderStats& stats() const { return m_stats; }
    u32 width() const { return m_width; }
    u32 height() const { return m_height; }

private:
    // Chunk meshes are sub-allocated from a few large GPU buffers ("pages") instead of creating
    // two D3D12/Vulkan resources per chunk: resource creation cost ~1 ms each and caused hitches.
    struct ArenaAlloc
    {
        u32 page = UINT32_MAX;
        u32 offset = 0;
        u32 size = 0;
        bool valid() const { return page != UINT32_MAX; }
    };
    struct ArenaPage
    {
        SDL_GPUBuffer* buffer = nullptr;
        std::vector<std::pair<u32, u32>> freeList; // (offset, size), sorted by offset
    };
    struct GpuMesh
    {
        ArenaAlloc vertices, indices;
        u32 indexCount = 0; // opaque; the water indices follow them in the same allocation
        u32 waterCount = 0;
        u64 bytes = 0;
    };
    struct PendingUpload
    {
        ChunkCoord coord;
        std::vector<MeshVertex> vertices;
        std::vector<u32> indices; // opaque, then water
        u32 opaqueCount = 0;
    };

    SDL_GPUShader* loadShader(const vfs::Vfs& vfs, const char* name, bool vertex, u32 uniformBuffers, u32 storageBuffers,
        u32 samplers = 0);
    bool createPipelines(const vfs::Vfs& vfs);
    bool createPalette(const BlockRegistry& blocks);
    bool createAvatarResources();
    bool createModelResources(const vfs::Vfs& vfs);
    bool ensurePrimMesh(u16 key, void* copyPass);
    void uploadModels(void* cmd, const model::ModelDrawList& list, const glm::vec3& cameraPos);
    void drawModelGroups(void* pass, void* cmd, const FrameView& view, SDL_GPUGraphicsPipeline* pipeline,
        std::span<const model::OrderedModelGroup> groups);
    void drawModels(void* pass, void* cmd, const FrameView& view);
    void drawTranslucentModels(void* pass, void* cmd, const FrameView& view);
    void releaseModelResources();
    bool createParticleResources(const vfs::Vfs& vfs);
    void uploadParticles(void* cmd, const vfx::ParticleDrawList& list);
    void drawParticles(void* pass, void* cmd, const FrameView& view, u32 lightCount);
    void releaseParticleResources();
    bool createSignResources(const vfs::Vfs& vfs);
    void drawSigns(void* pass, void* cmd, const FrameView& view, u32 lightCount);
    void releaseSignResources();
    bool uploadMarks(void* cmd, const WorldMarks& marks);
    void drawMarks(void* cmd, SDL_GPUTexture* target, const WorldMarks& marks);
    void releaseMarkResources();
    void ensureTargets(u32 w, u32 h); // depth + the HDR scene colour, at the window's size
    void drawWorldPass(void* pass, void* cmd, const FrameView& view, u32 lightCount, u32 avatarCount, const float jig[8]);
    void releaseMesh(GpuMesh& m);
    void flushUploads(void* cmd);
    bool arenaAlloc(u32 size, ArenaAlloc& out);
    void arenaFree(ArenaAlloc& a);

    SDL_Window* m_window = nullptr;
    SDL_GPUDevice* m_device = nullptr;
    SDL_GPUGraphicsPipeline* m_skyPipeline = nullptr;
    SDL_GPUGraphicsPipeline* m_voxelPipeline = nullptr;
    SDL_GPUGraphicsPipeline* m_wirePipeline = nullptr;
    SDL_GPUGraphicsPipeline* m_waterPipeline = nullptr;
    SDL_GPUGraphicsPipeline* m_entityPipeline = nullptr;
    // Colour grade: the world's HDR target, sampled by a full-screen pass into the window.
    SDL_GPUGraphicsPipeline* m_gradePipeline = nullptr;
    SDL_GPUSampler* m_gradeSampler = nullptr;
    SDL_GPUTexture* m_scene = nullptr;
    ColorGrade m_grade;
    float m_brightness = 1.0f;
    // Game UI (Stage 6B).
    bool uploadUi(void* cmd, const ui::DrawList& list, const ui::Atlas& atlas);
    void drawUi(void* pass);
    static void imguiUiCallback(const ImDrawList* list, const ImDrawCmd* cmd);
    const ui::DrawList* m_uiFrameList = nullptr; // set while the overlay pass runs
    void* m_uiFramePass = nullptr;
    void* m_uiFrameCmd = nullptr;
    bool m_uiQueuedInImgui = false;
    SDL_GPUGraphicsPipeline* m_uiPipeline = nullptr;
    SDL_GPUGraphicsPipeline* m_markPipeline = nullptr; // world marks (WorldMarks.h)
    SDL_GPUBuffer* m_markVertices = nullptr;
    SDL_GPUBuffer* m_markIndices = nullptr;
    SDL_GPUTransferBuffer* m_markUpload = nullptr;
    u32 m_markVertexCapacity = 0, m_markIndexCapacity = 0; // bytes
    SDL_GPUTexture* m_uiTexture = nullptr;
    SDL_GPUSampler* m_uiSampler = nullptr;
    SDL_GPUBuffer* m_uiVertices = nullptr;
    SDL_GPUTransferBuffer* m_uiUpload = nullptr;
    u32 m_uiVertexCapacity = 0, m_uiAtlasVersion = 0;
    i32 m_uiAtlasSize = 0;
    // Models (Stage 7).
    struct GpuPrimMesh
    {
        SDL_GPUBuffer* vertices = nullptr;
        SDL_GPUBuffer* indices = nullptr;
        u32 indexCount = 0;
    };
    SDL_GPUGraphicsPipeline* m_modelPipeline = nullptr;
    SDL_GPUGraphicsPipeline* m_modelTranslucentPipeline = nullptr;
    SDL_GPUBuffer* m_modelInstances = nullptr;
    SDL_GPUBuffer* m_modelRects = nullptr;
    SDL_GPUTransferBuffer* m_modelUpload = nullptr;
    SDL_GPUTexture* m_modelTex = nullptr;
    SDL_GPUSampler* m_modelSampler = nullptr;
    SDL_GPUTexture* m_compositeTex = nullptr;
    SDL_GPUTransferBuffer* m_compositeUpload = nullptr;
    u32 m_modelAtlasVersion = 0;
    std::unordered_map<u16, GpuPrimMesh> m_primMeshes;
    std::vector<model::OrderedModelGroup> m_modelGroups;            // opaque draws this frame, by mesh
    std::vector<model::OrderedModelGroup> m_translucentModelGroups; // translucent draws this frame, back-to-front
    // Particles (docs/VFX.md): additive instances, then alpha ones, in one buffer.
    SDL_GPUGraphicsPipeline* m_particleAddPipeline = nullptr;
    SDL_GPUGraphicsPipeline* m_particleAlphaPipeline = nullptr;
    SDL_GPUBuffer* m_particleInstances = nullptr;
    SDL_GPUTransferBuffer* m_particleUpload = nullptr;
    SDL_GPUTexture* m_particleTex = nullptr;
    SDL_GPUSampler* m_particleSampler = nullptr;
    u32 m_particleAdd = 0, m_particleAlpha = 0; // this frame's counts
    // Signposts (RendererSigns.cpp).
    SDL_GPUGraphicsPipeline* m_signPipeline = nullptr;
    SDL_GPUSampler* m_signSampler = nullptr;
    std::unordered_map<u32, SDL_GPUTexture*> m_signTextures;
    u32 m_nextSignTexture = 1;
    std::string m_capturePath;
    bool writeCapture(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* shot, SDL_GPUTexture* swapchain);
    SDL_GPUBuffer* m_cube = nullptr;
    SDL_GPUBuffer* m_instances = nullptr;
    SDL_GPUTransferBuffer* m_instanceUpload = nullptr;
    SDL_GPUBuffer* m_palette = nullptr;
    SDL_GPUTexture* m_atlas = nullptr;
    SDL_GPUSampler* m_atlasSampler = nullptr;
    SDL_GPUBuffer* m_lookup = nullptr;
    u32 m_atlasVersion = 0;
    SDL_GPUBuffer* m_lights = nullptr;
    SDL_GPUTransferBuffer* m_lightUpload = nullptr;
    SDL_GPUTexture* m_depth = nullptr;
    u32 m_depthW = 0, m_depthH = 0;
    std::string m_driver;
    std::string m_deviceName;
    std::string m_shaderSource = "none";
    u32 m_width = 0, m_height = 0;
    bool m_vsync = true;
    const char* m_presentMode = "vsync";

    std::vector<ArenaPage> m_pages;
    SDL_GPUTransferBuffer* m_meshUpload = nullptr; // persistent staging buffer, cycled per frame
    std::unordered_map<ChunkCoord, GpuMesh, ChunkCoordHash> m_meshes;
    std::vector<PendingUpload> m_pending;
    RenderStats m_stats;
};

} // namespace bq::client
