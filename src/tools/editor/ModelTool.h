#pragma once
// The Model Builder tab (Stage 7 milestone 5, docs/TOOLS_EDITOR.md): a node outliner with drag
// re-parenting, primitives, pivots, colours and material slots, face textures with a pixel
// painter, sockets with gear previews, node sets, all drawn by the game's model pipeline.
#include "EditorTool.h"

#include "bq/edit/ModelDocument.h"
#include "bq/model/ModelDraw.h"

#include <map>
#include <string>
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
    bool focusBounds(glm::vec3& lo, glm::vec3& hi) const override;
    bool frontView() const override { return true; }

    // The node a ray hits first (its primitive's box), or -1.
    i32 pickNode(glm::vec3 origin, glm::vec3 dir) const;

    i32 selected = -1;
    int selectedSocket = -1; // when set, the gizmo moves the socket
    bool pivotMode = false;  // the gizmo moves the node's pivot, leaving its shape in place

private:
    void drawOutliner(EditorContext& ctx);
    void drawTreeNode(const std::vector<std::vector<i32>>& children, i32 i);
    void drawNode(EditorContext& ctx);
    void drawFaces(EditorContext& ctx, model::ModelNode& n);
    void drawSockets(EditorContext& ctx);
    void drawSets(EditorContext& ctx);
    void drawModelPanel(EditorContext& ctx);
    void drawTextures(EditorContext& ctx);
    void drawPainter(EditorContext& ctx);
    void shortcuts();
    void movePivot(const glm::vec3& localDelta);
    void resetSelection();
    std::vector<std::string> modelFiles(const EditorContext& ctx) const;

    model::ModelDrawList m_draw;
    struct GearPreview
    {
        std::string file;
        model::Model model;
    };
    std::map<std::string, GearPreview> m_gear; // socket name -> model shown on it
    char m_nameBuf[64] = {};
    i32 m_nameFor = -1;
    glm::vec3 m_euler{0.0f};
    i32 m_eulerFor = -1;
    u64 m_eulerRev = ~0ull;
    char m_newSocket[32] = "hand_r";
    char m_newSet[32] = "upper_body";
    bool m_showHeight = true;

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
};

} // namespace bq::editor
