#pragma once
// Raylib + OpenGL 4.3 renderer (test branch): sky pass, voxel chunk meshes (32 MB arena pages,
// frustum-culled, front-to-back, base-vertex draws), material palette + point lights in SSBOs,
// and the ImGui overlay pass. Reversed-Z depth (D32F, clear 0, GEQUAL, glClipControl ZERO_TO_ONE).
// The world is drawn in linear light into an RGBA16F HDR FBO; a colour grade pass tonemaps it
// into the window, and the overlay draws on top of that.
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

#include <span>
#include <string>
#include <unordered_map>
#include <vector>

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
inline constexpr u32 kMaxModelFaceRects = 32768; // textured faces per frame
inline constexpr u32 kMaxParticleInstances = vfx::kMaxParticles; // docs/VFX.md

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
    glm::mat4 skyInvViewProj{1.0f};
    glm::vec3 cameraPos{0.0f};
    glm::vec3 sunDir{0.0f, 1.0f, 0.0f};
    float sunIntensity = 2.6f;
    glm::vec3 sunColor{1.0f, 0.93f, 0.82f};
    glm::vec3 skyAmbient{0.42f, 0.52f, 0.68f};
    glm::vec3 groundAmbient{0.20f, 0.17f, 0.14f};
    glm::vec3 zenith{0.18f, 0.36f, 0.75f};
    glm::vec3 horizon{0.62f, 0.74f, 0.88f};
    float caveAmbient = 0.08f;
    glm::vec3 caveLight{0.05f, 0.055f, 0.07f};
    float plantFade = 0.0f;
    float fogStart = 200.0f, fogEnd = 380.0f;
    float time = 0.0f;
    bool wireframe = false;
    bool underwater = false;
    bool highlightBlock = false;
    glm::ivec3 highlightCell{0};
    glm::vec3 highlightColor{0.0f};
    bool jiggleBlock = false;
    glm::ivec3 jiggleCell{0};
    glm::vec3 jiggleScale{1.0f};
    u32 jiggleMaterial = 0;
    std::vector<GpuPointLight> lights;
    std::vector<AvatarInstance> avatars;
    const model::ModelDrawList* models = nullptr;
    const vfx::ParticleDrawList* particles = nullptr;
    const std::vector<SignDraw>* signs = nullptr;
    const WorldMarks* marks = nullptr;
    std::vector<SubView> subViews;
};

struct MarkVertex
{
    float pos[3];
    float uv[2];
    u32 color;
};

struct RenderStats
{
    u32 meshes = 0;
    u32 arenaPages = 0;
    u32 drawn = 0;
    u32 culled = 0;
    u64 triangles = 0;
    u64 gpuBytes = 0;
    u32 uploadsLastFrame = 0;
    u32 avatars = 0;
    u32 modelParts = 0;
    u32 particles = 0;
    double uploadMs = 0.0, acquireMs = 0.0, submitMs = 0.0;
};

class Renderer
{
public:
    bool init(const vfs::Vfs& vfs, const std::string& preferredDriver, bool debugLayer,
        const BlockRegistry& blocks, bool vsync);
    void shutdown();

    bool setVsync(bool vsync);
    bool vsync() const { return m_vsync; }
    const char* presentMode() const { return m_presentMode; }

    bool setAtlas(const AtlasLayout& atlas, const std::vector<AtlasLookupEntry>& lookup);
    i32 maxTextureSize() const { return 8192; }
    u32 atlasVersion() const { return m_atlasVersion; }
    bool setModelAtlas(const model::ModelAtlas& atlas);
    u32 modelAtlasVersion() const { return m_modelAtlasVersion; }
    bool uploadCompositeSlots(std::span<const model::DirtyCompositeSlot> dirty);
    bool setParticleAtlas(const vfx::ParticleAtlas& atlas);
    u32 createSignTexture(const u8* rgba, i32 w, i32 h);
    void releaseSignTexture(u32 id);

    void uploadMesh(ChunkCoord coord, const ChunkMesh& mesh);
    void removeColumn(ColumnCoord column);
    void clearMeshes();

    bool renderFrame(const FrameView& view, ImDrawData* imgui, const ui::DrawList* ui = nullptr, const ui::Atlas* uiAtlas = nullptr);
    void captureNextFrame(std::string pngPath) { m_capturePath = std::move(pngPath); }
    void setColorGrade(const ColorGrade& grade) { m_grade = grade; }
    bool loadColorGrade(const vfs::Vfs& vfs);
    const ColorGrade& colorGrade() const { return m_grade; }
    void drawUiAfterImguiBackground();

    const std::string& driverName() const { return m_driver; }
    const std::string& deviceName() const { return m_deviceName; }
    const std::string& shaderSource() const { return m_shaderSource; }
    const RenderStats& stats() const { return m_stats; }
    u32 width() const { return m_width; }
    u32 height() const { return m_height; }

private:
    struct ArenaAlloc
    {
        u32 page = UINT32_MAX;
        u32 offset = 0;
        u32 size = 0;
        bool valid() const { return page != UINT32_MAX; }
    };
    struct ArenaPage
    {
        u32 buffer = 0; // GL_ARRAY_BUFFER + GL_ELEMENT_ARRAY_BUFFER
        u32 vao = 0;    // binds buffer at location 0 (uint2) + EBO
        std::vector<std::pair<u32, u32>> freeList;
    };
    struct GpuMesh
    {
        ArenaAlloc vertices, indices;
        u32 indexCount = 0;
        u32 waterCount = 0;
        u64 bytes = 0;
    };
    struct PendingUpload
    {
        ChunkCoord coord;
        std::vector<MeshVertex> vertices;
        std::vector<u32> indices;
        u32 opaqueCount = 0;
    };

    bool createPipelines(const vfs::Vfs& vfs);
    bool createPalette(const BlockRegistry& blocks);
    bool createAvatarResources();
    bool createModelResources(const vfs::Vfs& vfs);
    bool ensurePrimMesh(u16 key);
    void uploadModels(const model::ModelDrawList& list, const glm::vec3& cameraPos);
    void drawModelGroups(const FrameView& view, bool translucent, std::span<const model::OrderedModelGroup> groups);
    void drawModels(const FrameView& view);
    void drawTranslucentModels(const FrameView& view);
    void releaseModelResources();
    bool createParticleResources(const vfs::Vfs& vfs);
    void uploadParticles(const vfx::ParticleDrawList& list);
    void drawParticles(const FrameView& view, u32 lightCount);
    void releaseParticleResources();
    bool createSignResources(const vfs::Vfs& vfs);
    void drawSigns(const FrameView& view, u32 lightCount);
    void releaseSignResources();
    bool uploadMarks(const WorldMarks& marks);
    void drawMarks(const WorldMarks& marks);
    void releaseMarkResources();
    void ensureTargets(u32 w, u32 h);
    void drawWorldPass(const FrameView& view, u32 lightCount, u32 avatarCount, const float jig[8]);
    void releaseMesh(GpuMesh& m);
    void flushUploads();
    bool arenaAlloc(u32 size, ArenaAlloc& out);
    void arenaFree(ArenaAlloc& a);

    bool m_ready = false;
    u32 m_emptyVao = 0;

    // Shader programs (GLuint)
    u32 m_skyProg = 0;
    u32 m_voxelProg = 0;
    u32 m_waterProg = 0;
    u32 m_entityProg = 0;
    u32 m_gradeProg = 0;
    u32 m_fsaaProg = 0;
    u32 m_uiProg = 0;
    u32 m_markProg = 0;
    u32 m_modelProg = 0;
    u32 m_particleProg = 0;
    u32 m_signProg = 0;

    // HDR scene FBO + D32F depth texture, and LDR graded FBO for post-grade FSAA
    u32 m_sceneFbo = 0;
    u32 m_sceneTex = 0;
    u32 m_depthTex = 0;
    u32 m_gradeFbo = 0;
    u32 m_gradeTex = 0;
    u32 m_depthW = 0, m_depthH = 0;
    ColorGrade m_grade;

    // Game UI (Stage 6B)
    bool uploadUi(const ui::DrawList& list, const ui::Atlas& atlas);
    void drawUi();
    static void imguiUiCallback(const ImDrawList* list, const ImDrawCmd* cmd);
    const ui::DrawList* m_uiFrameList = nullptr;
    bool m_uiQueuedInImgui = false;

    u32 m_markVao = 0, m_markVertices = 0, m_markIndices = 0;
    u32 m_markVertexCapacity = 0, m_markIndexCapacity = 0;
    u32 m_uiTexture = 0;
    u32 m_uiVao = 0, m_uiVertices = 0;
    u32 m_uiVertexCapacity = 0, m_uiAtlasVersion = 0;
    i32 m_uiAtlasSize = 0;

    // Models (Stage 7)
    struct GpuPrimMesh
    {
        u32 vao = 0;
        u32 vertices = 0;
        u32 indices = 0;
        u32 indexCount = 0;
    };
    u32 m_modelInstances = 0;
    u32 m_modelRects = 0;
    u32 m_modelTex = 0;
    u32 m_compositeTex = 0;
    u32 m_modelAtlasVersion = 0;
    std::unordered_map<u16, GpuPrimMesh> m_primMeshes;
    std::vector<model::OrderedModelGroup> m_modelGroups;
    std::vector<model::OrderedModelGroup> m_translucentModelGroups;

    // Particles
    u32 m_particleVao = 0, m_particleInstances = 0;
    u32 m_particleTex = 0;
    u32 m_particleAdd = 0, m_particleAlpha = 0;

    // Signposts
    std::unordered_map<u32, u32> m_signTextures;
    u32 m_nextSignTexture = 1;

    std::string m_capturePath;
    void writeCapture();

    // Avatars
    u32 m_avatarVao = 0, m_cube = 0, m_instances = 0;

    // Palette, lights, atlas
    u32 m_palette = 0; // SSBO binding 1
    u32 m_atlas = 0;
    u32 m_lookup = 0;  // SSBO binding 3
    u32 m_atlasVersion = 0;
    u32 m_lights = 0;  // SSBO binding 2

    std::string m_driver = "OpenGL 4.3 (raylib)";
    std::string m_deviceName;
    std::string m_shaderSource = "none";
    u32 m_width = 0, m_height = 0;
    bool m_vsync = true;
    const char* m_presentMode = "vsync";

    std::vector<ArenaPage> m_pages;
    std::unordered_map<ChunkCoord, GpuMesh, ChunkCoordHash> m_meshes;
    std::vector<PendingUpload> m_pending;
    RenderStats m_stats;
};

} // namespace bq::client
