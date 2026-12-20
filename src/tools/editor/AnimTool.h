#pragma once
// The Animation Editor tab (Stage 7 milestone 6, docs/TOOLS_EDITOR.md): a clip played on a model,
// a dope sheet and curve view of its tracks, keys set from the gizmo or with K, easing per key,
// events, onion skins, a layered preview over another clip and the nodes a model lacks.
#include "EditorTool.h"
#include "GltfImport.h"
#include "QuadViewport.h"

#include "bq/edit/AnimDocument.h"
#include "bq/model/ModelDraw.h"

#include <set>
#include <string>
#include <vector>

namespace bq::editor
{

class AnimTool final : public DocumentTool<edit::AnimDocument>
{
public:
    AnimTool() { doc.newClip("idle", 1.0f, true); }
    const char* name() const override { return "Animation"; }
    const char* extension() const override { return ".bqanim"; }
    bool frontView() const override { return true; }
    std::filesystem::path folder(const vfs::WorkspacePaths& p) const override { return p.assetsRoot / "animations"; }
    std::filesystem::path suggestedPath(const vfs::WorkspacePaths& p) const override;
    void newDocument() override;
    const char* newKind() const override { return "animation"; }
    // A plain name goes in the folder of the model it plays on (animations/<model>/<name>.bqanim).
    std::filesystem::path newFilePath(const vfs::WorkspacePaths& p, const std::string& name) const override;
    std::string createFile(const std::filesystem::path& file, const std::filesystem::path& from) override;
    void nameNew(const std::string& id) override { doc.rename(id); }
    std::string openFile(const std::filesystem::path& file) override;
    std::string saveFile(const std::filesystem::path& file) override;
    void drawPanels(EditorContext& ctx) override;
    void drawViewport(EditorContext& ctx) override;
    void buildScene(EditorContext& ctx, client::FrameView& view) override;
    bool focusBounds(glm::vec3& lo, glm::vec3& hi) const override;
    bool handlesCamera() const override { return m_quad.enabled; }
    void frameCamera(client::ViewCamera& cam) override { m_quad.frame(*this, cam); }
    void applyOptions(const CommandLine& cli) override; // --time T (seconds), --select NODE, --curves, --onion

    // The model the clip plays on (headless callers and the self-test set it directly).
    void setModel(model::Model m, std::string id);
    const model::Model& previewModel() const { return m_model; }
    const std::string& modelId() const { return m_modelId; }
    const std::filesystem::path& assetsRoot() const { return m_assetsRoot; }
    GltfImporter& importer() { return m_import; }
    // The pose shown at `time`: the clip over the rest pose, or over the base clip when the
    // layered preview is on.
    void poseAt(float t, model::Pose& out) const;
    // Keys the selected node's position, rotation and scale at the playhead (K).
    bool keySelected();

    float time = 0.0f;
    bool playing = false;
    float speed = 1.0f;
    i32 selected = -1; // node in the preview model
    float fps = 30.0f; // key and scrub snapping; 0 = free

    // Selected keys by (track, time): stays valid while keys move and tracks re-sort.
    struct KeySel
    {
        size_t track = 0;
        float time = 0.0f;
    };
    std::vector<KeySel> keySel;
    std::vector<edit::KeyRef> selectedRefs() const;

private:
    void advance(float dt);
    float snap(float t) const;
    void loadPendingModel(EditorContext& ctx);
    std::vector<std::string> assetFiles(const std::filesystem::path& dir, const char* ext) const;
    void shortcuts(EditorContext& ctx);
    void selectKey(size_t track, float t, bool add);
    bool isSelected(size_t track, float t) const;
    void dropMissingSelection();

    void drawViewportToolbar(EditorContext& ctx);
    void drawViewportScene(EditorContext& ctx, const std::vector<glm::mat4>& mats, int gizmoId);
    void drawClipPanel(EditorContext& ctx);
    void drawKeyPanel(EditorContext& ctx);
    void drawEventsPanel(EditorContext& ctx);
    void drawTimeline(EditorContext& ctx);
    void drawDopeSheet(EditorContext& ctx, float left, float width);
    void drawCurves(EditorContext& ctx, float left, float width);

    model::Model m_model;
    std::string m_modelId, m_pendingModel, m_pendingSelect;
    std::filesystem::path m_assetsRoot;
    model::ModelDrawList m_draw;
    GltfImporter m_import;
    QuadViewport m_quad;

    // Timeline view.
    bool m_curves = false;
    std::set<std::string> m_collapsed;
    int m_selEvent = -1;
    bool m_dragKeys = false, m_dragEvent = false, m_scrubbing = false, m_boxSelect = false;
    float m_dragStart = 0.0f, m_dragApplied = 0.0f;
    glm::vec2 m_boxFrom{0.0f};
    int m_curveDrag = -1, m_curveAxis = -1; // key index and component being dragged in the curve view
    edit::KeyClipboard m_clipboard;

    // Previews.
    bool m_onion = false;
    float m_onionStep = 0.1f;
    bool m_layered = false;
    std::string m_baseFile;
    model::Clip m_baseClip;
    std::string m_maskSet = "upper_body";
    char m_nameBuf[64] = {};
    u64 m_nameRev = ~0ull;
    char m_newEvent[32] = "hit";
};

} // namespace bq::editor
