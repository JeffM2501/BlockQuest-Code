#pragma once
// One tab of the Editor (Stage 7, docs/TOOLS_EDITOR.md): a document type, its files, panels and
// what it adds to the 3D view. Opening and saving need no window, so --selftest drives the
// tools headless.
#include "Gizmo.h"

#include "bq/game/GameContent.h"
#include "bq/model/ModelDraw.h"
#include "bq/vfs/AssetSystem.h"

#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <string>

namespace bq::client
{
class Renderer;
struct FrameView;
} // namespace bq::client
namespace bq::ui
{
struct DrawList;
class Atlas;
} // namespace bq::ui

namespace bq::editor
{

// Model face textures (assets/textures/models/*.png), shared by the tabs that draw models. The
// Model tab's pixel painter edits `images` in place; the app re-packs and uploads the atlas
// whenever `dirty` is set.
struct EditorTextures
{
    std::filesystem::path folder;
    std::map<std::string, TileImage> images; // by id (path under the folder, no extension)
    std::set<std::string> unsaved;           // painted or new since the last save
    model::ModelAtlas atlas;
    bool dirty = true;

    void load(const std::filesystem::path& dir); // reads every PNG under `dir`
    void rebuild();                              // packs `images` into `atlas`
    std::string save(const std::string& id);     // writes the PNG; error, empty on success
};

struct EditorContext
{
    const GameContent* content = nullptr;
    vfs::AssetSystem* assets = nullptr;
    client::Renderer* renderer = nullptr; // null when headless
    client::ViewCamera* camera = nullptr;
    Gizmo* gizmo = nullptr;
    EditorTextures* textures = nullptr;
    GizmoView view;            // this frame's viewport, mouse and camera
    bool viewportMouse = false; // the mouse is over the 3D view, not an ImGui window
    glm::vec4 viewRect{0.0f};   // the free middle of the window (x, y, w, h), where the 3D view sits
    std::function<void(std::string)> status; // a message for the status bar
};

// Writes bytes to a file through a temporary, creating folders. Empty on success.
std::string writeFileAtomic(const std::filesystem::path& file, std::span<const u8> bytes);
std::string writeFileAtomic(const std::filesystem::path& file, std::string_view text);
bool readFileBytes(const std::filesystem::path& file, std::vector<u8>& out);

class EditorTool
{
public:
    virtual ~EditorTool() = default;

    virtual const char* name() const = 0;      // tab label
    virtual const char* extension() const = 0; // ".stamp.json", ".bqmodel", ".bqanim"
    virtual std::filesystem::path folder(const vfs::WorkspacePaths& paths) const = 0;
    // Where Save puts an untitled document (inside folder()).
    virtual std::filesystem::path suggestedPath(const vfs::WorkspacePaths& paths) const = 0;

    virtual void newDocument() = 0;
    virtual std::string openFile(const std::filesystem::path& file) = 0; // error, empty on success
    virtual std::string saveFile(const std::filesystem::path& file) = 0;

    virtual bool dirty() const = 0;
    virtual bool canUndo() const = 0;
    virtual bool canRedo() const = 0;
    virtual std::string undoLabel() const = 0;
    virtual std::string redoLabel() const = 0;
    virtual void undo() = 0;
    virtual void redo() = 0;

    // ImGui panels ("Outliner", "Properties", ...) and the 3D view's overlay and input.
    virtual void drawPanels(EditorContext&) {}
    virtual void drawViewport(EditorContext&) {}
    // What the 3D view draws this frame (boxes, lights).
    virtual void buildScene(EditorContext&, client::FrameView&) {}
    // The renderer's chunk meshes were cleared (another tab took the view): upload again.
    virtual void sceneReset() {}
    // Command-line options for the open document (the Animation tab's --time).
    virtual void applyOptions(const CommandLine&) {}
    // A 2D tab (the UI tab) draws its own page in the middle: no grid, no fly camera.
    virtual bool usesScene() const { return true; }
    // Game-UI drawing for this frame (the UI tab's preview), handed to the renderer, which draws
    // it where drawViewport called Renderer::drawUiAfterImguiBackground.
    virtual const ui::DrawList* uiDrawList() const { return nullptr; }
    virtual const ui::Atlas* uiAtlas() const { return nullptr; }
    // Models face -Z: their tabs open looking at the front rather than the camera's default.
    virtual bool frontView() const { return false; }
    // A box to frame with F, or false when there is nothing to look at.
    virtual bool focusBounds(glm::vec3& lo, glm::vec3& hi) const
    {
        (void)lo;
        (void)hi;
        return false;
    }

    std::filesystem::path path; // the open file; empty = untitled
};

// Document-backed boilerplate: undo / redo / dirty forward to `doc`.
template <class Doc>
class DocumentTool : public EditorTool
{
public:
    bool dirty() const override { return doc.dirty(); }
    bool canUndo() const override { return doc.canUndo(); }
    bool canRedo() const override { return doc.canRedo(); }
    std::string undoLabel() const override { return doc.undoLabel(); }
    std::string redoLabel() const override { return doc.redoLabel(); }
    void undo() override { doc.undo(); }
    void redo() override { doc.redo(); }

    Doc doc;

protected:
    template <class... A>
    explicit DocumentTool(A&&... args) : doc(std::forward<A>(args)...)
    {
    }
};

} // namespace bq::editor
