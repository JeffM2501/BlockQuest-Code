#pragma once
// The Model Builder tab (Stage 7 milestone 5, docs/TOOLS_EDITOR.md): a node outliner with drag
// re-parenting, primitives, pivots, colours and material slots, face textures with a pixel
// painter, sockets with gear previews, node sets, all drawn by the game's model pipeline.
#include "EditorTool.h"

#include "bq/edit/ModelDocument.h"
#include "bq/model/ModelDraw.h"

#include <array>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace bq::editor
{

class ModelTool final : public DocumentTool<edit::ModelDocument>
{
public:
    ModelTool() { doc.newModel(); }
    const char* name() const override { return "Model"; }
    const char* extension() const override { return ".bqmodel"; }
    std::filesystem::path folder(const vfs::WorkspacePaths& p) const override { return p.assetsRoot / "models"; }
    std::filesystem::path suggestedPath(const vfs::WorkspacePaths& p) const override { return folder(p) / "untitled.bqmodel"; }
    void newDocument() override;
    const char* newKind() const override { return "model"; }
    std::string openFile(const std::filesystem::path& file) override;
    std::string saveFile(const std::filesystem::path& file) override;
    void drawPanels(EditorContext& ctx) override;
    void drawViewport(EditorContext& ctx) override;
    void buildScene(EditorContext& ctx, client::FrameView& view) override;
    void applyOptions(const CommandLine& cli) override;
    bool focusBounds(glm::vec3& lo, glm::vec3& hi) const override;
    bool frontView() const override { return true; }
    bool handlesCamera() const override { return m_quadView; }
    void frameCamera(client::ViewCamera& cam) override;

    // The node a ray hits first (its primitive's box), or -1.
    i32 pickNode(glm::vec3 origin, glm::vec3 dir) const;

    i32 selected = -1;
    int selectedSocket = -1; // when set, the gizmo moves the socket
    bool pivotMode = false;  // the gizmo moves the node's pivot, leaving its shape in place

private:
    enum class QuadKind
    {
        Top,
        Perspective,
        Front,
        Side
    };
    struct QuadSlot
    {
        QuadKind kind = QuadKind::Perspective;
        const char* title = "";
        glm::vec4 rect{0.0f};
    };

    void initOrthoCameras();
    void toggleQuadView();
    std::array<QuadSlot, 4> quadSlots(const EditorContext& ctx) const;
    client::ViewCamera* quadCamera(EditorContext& ctx, int q);
    int quadAt(const std::array<QuadSlot, 4>& slots, glm::vec2 pos) const;
    void drawQuadGrid(const EditorContext& subCtx, QuadKind kind) const;
    void drawViewportScene(EditorContext& ctx, const std::vector<glm::mat4>& mats, int gizmoId, bool& boundsActive, bool& gizmoHovered, bool& gizmoActive);
    void drawViewportToolbar(EditorContext& ctx);
    void drawOutliner(EditorContext& ctx);
    void drawTreeNode(EditorContext& ctx, const std::vector<std::vector<i32>>& children, i32 i, bool& mutated);
    bool drawAddPrimitiveItems(i32 parent);
    void drawNodeContextMenu(EditorContext& ctx, i32 idx);
    void drawSocketContextMenu(EditorContext& ctx, size_t si);
    void drawEmptyContextMenu(EditorContext& ctx);
    void drawNode(EditorContext& ctx);
    void drawFaces(EditorContext& ctx, model::ModelNode& n);
    void drawSockets(EditorContext& ctx);
    void drawSets(EditorContext& ctx);
    void drawModelPanel(EditorContext& ctx);
    void drawOutfits(EditorContext& ctx);
    void drawTextures(EditorContext& ctx);
    void drawPainter(EditorContext& ctx);
    void rebuildOutfit(EditorContext& ctx);
    void syncOutfitForModel(const EditorContext& ctx, const std::filesystem::path& file);
    void loadRefBody(const EditorContext& ctx);
    void evaluateEditedModel(const model::Model& m, std::vector<glm::mat4>& outMats) const;
    void shortcuts(EditorContext& ctx);
    void movePivot(const glm::vec3& localDelta);
    void copyNode(EditorContext& ctx, i32 idx);
    void cutNode(EditorContext& ctx, i32 idx);
    void pasteNode(EditorContext& ctx, i32 parent);
    void deleteNode(i32 idx);
    void deleteSocket(size_t si);
    void startRename(i32 idx);
    void frameNode(EditorContext& ctx, i32 idx) const;
    void resetSelection();
    std::vector<std::string> modelFiles(const EditorContext& ctx) const;

    model::ModelDrawList m_draw;
    struct GearPreview
    {
        std::string file;
        model::Model model;
        std::string socket;
        u32 primaryOverride = 0;
        u32 accentOverride = 0;
        u32 materialOverride = 0;
    };
    std::map<std::string, GearPreview> m_gear; // socket name -> model shown on it
    std::vector<GearPreview> m_wear;           // bone-bound / CLI wearable previews (--wear)
    std::string m_pendingWear;

    // Interactive outfit preview (hair, accessories, armor & equipment presets on the edited model).
    bool m_showOutfit = false;
    bool m_outfitDirty = true;
    bool m_outfitInit = false;
    bool m_outfitSyncPending = false;
    model::CharacterLook m_outfitLook;
    int m_outfitPreset = 0;
    int m_outfitMob = -1;
    u32 m_outfitSeed = 1;
    std::vector<GearPreview> m_outfitWear;
    std::unordered_map<std::string, model::Model> m_wearCache;

    // Reference body preview (shown underneath when editing hair, accessories, or armor).
    bool m_showRefBody = false;
    bool m_refBodyDirty = false;
    bool m_refBodyValid = false;
    std::string m_refBodyFile = "humanoid.bqmodel";
    std::string m_refSocket;
    model::Model m_refBody;
    std::vector<glm::mat4> m_refBodyMats;
    char m_nameBuf[64] = {};
    i32 m_nameFor = -1;
    glm::vec3 m_euler{0.0f};
    i32 m_eulerFor = -1;
    u64 m_eulerRev = ~0ull;
    char m_newSocket[32] = "hand_r";
    char m_newSet[32] = "upper_body";
    bool m_showHeight = true;
    bool m_boundsDragging = false;
    bool m_boundsValid = false;
    i32 m_boundsNode = -1;
    bool m_boundsFlat[3] = {false, false, false};
    glm::vec3 m_boundsSnapScale{0.05f};
    glm::mat4 m_boundsBase{1.0f};
    edit::ModelClipboard m_clipboard;
    i32 m_renamingNode = -1;
    bool m_renameFocus = false;
    char m_renameBuf[64] = {};
    bool m_rmbArmed = false;
    glm::vec2 m_rmbDownPos{0.0f};
    bool m_openViewportCtx = false;
    i32 m_ctxNode = -1;

    // Quad viewport mode (Top, Perspective, Front, Side).
    bool m_quadView = false;
    bool m_orthoInit = false;
    client::ViewCamera m_orthoTop;
    client::ViewCamera m_orthoFront;
    client::ViewCamera m_orthoSide;
    int m_activeQuad = 1; // 0=Top, 1=Perspective, 2=Front, 3=Side
    int m_dragQuad = -1;
    int m_ctxQuad = -1;

    // Pixel painter.
    std::string m_paintId;
    u32 m_paintColor = 0xC0A080FFu;
    int m_paintTool = 0; // 0 pencil, 1 fill, 2 eraser
    std::vector<u32> m_recent;
    std::vector<std::vector<u8>> m_paintUndo;
    bool m_stroke = false;
    char m_newTexName[48] = {};
    int m_newTexSize = 32;
    bool m_newTexTransparent = true;
    char m_texFilter[48] = {};
    char m_faceTexFilter[48] = {};
};

} // namespace bq::editor
