#pragma once
// The Stamp Builder tab (Stage 7 milestone 4, docs/TOOLS_EDITOR.md): brushes, shapes, layers,
// regions, markers, doorways, settings, live validation, a terrain preview through the game's own
// generator, and Test in game.
#include "EditorTool.h"

#include "bq/edit/StampDocument.h"
#include "bq/edit/StampPreview.h"
#include "bq/mesh/ChunkMesher.h"
#include "bq/model/AvatarAnim.h"
#include "bq/model/ModelDraw.h"
#include "bq/vfx/ParticleSystem.h"
#include "gpu/Renderer.h"

#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

namespace bq::editor
{

enum class StampMode : u8 { Place, Erase, Paint, Pick, Select, Marker, Zone, Door, Anchor, Decor, Vfx };
enum class StampBrush : u8 { Voxel, Line, Box, HollowBox, Flood };
enum class StampInk : u8 { Block, Air, Keep }; // what Place puts down

// Keeps the renderer's chunk meshes in step with the stamp: remeshes only the chunks around
// cells that changed.
class StampScene
{
public:
    void invalidate() { m_valid = false; }
    void forget(); // the renderer dropped its meshes
    // `revision`: the document's; nothing is compared while it and the layers stay the same.
    void update(const VoxelSampler& sampler, const edit::StampState& s, u64 revision, i32 lo, i32 hi, client::Renderer& r, const BlockRegistry& blocks);
    void showChunks(const VoxelSampler& sampler, const std::vector<ChunkCoord>& chunks, client::Renderer& r, const BlockRegistry& blocks);
    void clear(client::Renderer& r);
    void appendLights(const BlockRegistry& blocks, glm::vec3 eye, float time, std::vector<client::GpuPointLight>& out) const;
    const std::unordered_map<ChunkCoord, std::vector<MeshParticle>, ChunkCoordHash>& particles() const { return m_particles; }
    // Model blocks (fences): their models, turned and joined as in the game (ClientNodes.cpp).
    void appendModels(const BlockRegistry& blocks, model::ModelLibrary& models, const model::ModelAtlas* atlas, model::ModelDrawList& out);

private:
    void mesh(const VoxelSampler& sampler, ChunkCoord c, client::Renderer& r, const BlockRegistry& blocks);
    bool m_valid = false;
    std::vector<Voxel> m_voxels;
    glm::ivec3 m_size{-1};
    i32 m_lo = -1, m_hi = -1;
    u64 m_revision = ~0ull;
    std::unordered_map<ChunkCoord, std::vector<MeshLight>, ChunkCoordHash> m_chunks; // uploaded
    std::unordered_map<ChunkCoord, std::vector<MeshParticle>, ChunkCoordHash> m_particles;
    std::unordered_map<ChunkCoord, std::vector<MeshNode>, ChunkCoordHash> m_modelBlocks;
    std::unordered_map<const model::Model*, std::vector<glm::mat4>> m_rest;
};

class StampTool final : public DocumentTool<edit::StampDocument>
{
public:
    explicit StampTool(const GameContent& content);
    const char* name() const override { return "Stamp"; }
    const char* extension() const override { return ".stamp.json"; }
    std::filesystem::path folder(const vfs::WorkspacePaths& p) const override { return p.assetsRoot / "stamps"; }
    std::filesystem::path suggestedPath(const vfs::WorkspacePaths& p) const override;
    void newDocument() override;
    const char* newKind() const override { return "stamp"; }
    // A plain name gets its own folder (stamps/<name>/<name>.stamp.json), as the shipped stamps do.
    std::filesystem::path newFilePath(const vfs::WorkspacePaths& p, const std::string& name) const override;
    void nameNew(const std::string& id) override;
    std::string openFile(const std::filesystem::path& file) override;
    std::string saveFile(const std::filesystem::path& file) override;
    void drawPanels(EditorContext& ctx) override;
    void drawViewport(EditorContext& ctx) override;
    void buildScene(EditorContext& ctx, client::FrameView& view) override;
    void sceneReset() override;
    bool focusBounds(glm::vec3& lo, glm::vec3& hi) const override;

    // The voxel Place puts down with the current block, shape and orientation.
    Voxel ink() const;

private:
    void drawViewportToolbar(EditorContext& ctx);
    void drawBlocksSubToolbar(EditorContext& ctx, float topY);
    void drawRegion(EditorContext& ctx);
    void drawSelectedBlock(EditorContext& ctx);
    void drawSettings(EditorContext& ctx);
    void drawMarkers(EditorContext& ctx);
    void drawZones(EditorContext& ctx);
    void drawDecorAndVfx(EditorContext& ctx);
    void drawDecorGizmoBar(EditorContext& ctx, float topY);
    int pickDecoration(const client::Ray& ray, std::span<const glm::mat4> decMats, glm::vec3* hitPos = nullptr) const;
    int pickVfx(const client::Ray& ray, std::span<const glm::mat4> decMats) const;
    void drawProblems(EditorContext& ctx);
    void drawPreview(EditorContext& ctx);
    void refreshVfxPreview(EditorContext& ctx);
    void shortcuts(EditorContext& ctx);
    void applyClick(EditorContext& ctx, const edit::StampPick& pick);
    void applyDrag(glm::ivec3 a, glm::ivec3 b);
    std::optional<glm::ivec3> cursorCell(const edit::StampPick& pick) const;
    void resetView();
    void testInGame(EditorContext& ctx);
    i32 minLayer() const { return solo ? cutLayer : 0; }
    i32 maxLayer() const { return cutLayer; }

public:
    const GameContent* content;
    StampMode mode = StampMode::Place;
    StampBrush brush = StampBrush::Voxel;
    StampInk inkKind = StampInk::Block;
    MaterialId block = 1;
    VoxelShape shape = VoxelShape::Full;
    HeightLevel height = HeightLevel::Half;
    Orientation orient = Orientation::North;
    i32 cutLayer = 0;  // highest layer shown
    bool solo = false; // only the cut layer
    bool showLayerCells = true;

    bool hasSelection = false;
    glm::ivec3 selA{0}, selB{0};
    edit::StampClipboard clipboard;
    bool pasting = false;

    int markerType = 0;
    char markerTag[64] = {};
    int selectedMarker = -1;
    int zoneType = 0;
    char zoneTag[64] = {};
    int selectedZone = -1;
    int selectedDecor = -1;
    int selectedCollider = -1;
    int selectedVfx = -1;
    char newDecorModel[96] = "props/table_wood";
    char newVfxEffect[96] = "world.dust_motes";
    float decorSnap = 0.25f;
    float decorYaw = 0.0f;
    float decorYawStep = 45.0f;
    bool decorPlaceMode = false; // true: left-click places new prop/VFX; false: left-click selects + Gizmo (Shift+click places)
    bool showColliders = true;
    bool previewVfx = true;
    std::optional<glm::ivec3> highlight; // a problem's voxel

private:
    StampScene m_scene;
    std::unique_ptr<model::ModelLibrary> m_models; // for model blocks & decorations
    model::ModelDrawList m_modelDraw;
    std::unordered_map<const model::Model*, std::vector<glm::mat4>> m_decorRest;
    vfx::ParticleSystem m_vfx;
    std::shared_ptr<const vfx::VfxDefs> m_vfxDefs;
    vfx::ParticleDrawList m_particleDraw;
    std::vector<vfx::EffectLight> m_vfxLights;
    bool m_vfxAtlasLoaded = false;
    u64 m_vfxSyncRevision = ~0ull;
    std::vector<std::string> m_propModels;
    std::vector<std::string> m_vfxNames;
    bool m_catalogLoaded = false;
    bool m_dragging = false;
    bool m_focusSelected = false; // bring the Block properties panel forward after a Select click
    glm::ivec3 m_dragStart{0}, m_dragEnd{0};
    std::optional<glm::ivec3> m_lastStrokeCell;
    u64 m_strokeKey = 0;
    edit::StampPick m_pick;
    char m_blockFilter[64] = {};
    char m_selectedBlockFilter[64] = {};
    MaterialId m_replaceFrom = 1;
    MaterialId m_replaceTo = 1;
    char m_replaceFromFilter[64] = {};
    char m_replaceToFilter[64] = {};
    char m_idBuf[64] = {};
    glm::ivec3 m_resize{0}, m_shift{0};
    u64 m_issuesRevision = ~0ull;
    std::vector<edit::StampIssue> m_issues;

    bool m_previewOn = false;
    edit::TerrainPreview m_preview;
    edit::TerrainPreviewOptions m_previewOpts;
    u64 m_previewRevision = 0;
    u64 m_previewBuild = 0, m_previewShown = 0; // which preview the renderer holds (0 = the stamp)
    std::string m_previewError;
};

} // namespace bq::editor
