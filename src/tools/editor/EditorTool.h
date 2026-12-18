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
#include <string_view>
#include <vector>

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

// Model face textures (assets/textures/models/*.png and assets/textures/blocks/*.png prefixed
// "blocks/"), shared by the tabs that draw models. The Model tab's pixel painter edits `images`
// in place; the app re-packs and uploads the atlas whenever `dirty` is set.
struct EditorTextures
{
    std::filesystem::path folder;
    std::filesystem::path blocksFolder;
    std::map<std::string, TileImage> images; // by id (path under the folder, no extension; blocks prefixed "blocks/")
    std::set<std::string> unsaved;           // painted or new since the last save
    model::ModelAtlas atlas;
    bool dirty = true;

    void load(const std::filesystem::path& dir, const std::filesystem::path& blocksDir = {}); // reads every PNG under `dir` (and `blocksDir`)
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
    // True when the tool manages its own viewport cameras/grid (e.g. Model tab's quad viewport).
    virtual bool handlesCamera() const { return false; }
    // A box to frame with F, or false when there is nothing to look at.
    virtual bool focusBounds(glm::vec3& lo, glm::vec3& hi) const
    {
        (void)lo;
        (void)hi;
        return false;
    }
    virtual void frameCamera(client::ViewCamera& cam)
    {
        glm::vec3 lo, hi;
        if (focusBounds(lo, hi)) cam.frame(lo, hi);
    }

    // ---- New file (the Files panel's New button, docs/TOOLS_EDITOR.md)
    // What a new file is ("stamp", "screen") in the dialog's title and button.
    virtual const char* newKind() const { return name(); }
    // Where a new file called `name` (letters, digits, _ and -, '/' for a subfolder) goes.
    virtual std::filesystem::path newFilePath(const vfs::WorkspacePaths& p, const std::string& name) const
    {
        return folder(p) / (name + extension());
    }
    // Files a new one can start as a copy of (empty: blank only).
    virtual std::vector<std::filesystem::path> newTemplates(const vfs::WorkspacePaths& p) const;
    // Makes `file` on disk and opens it: blank, or a copy of `from` named after the new file.
    // Error, empty on success (then nothing is open from `from`: path is cleared).
    virtual std::string createFile(const std::filesystem::path& file, const std::filesystem::path& from);
    // Gives a new or copied document the new file's name (its id, clip name...).
    virtual void nameNew(const std::string& id) { (void)id; }
    // True when New adds to the open document (the UI tab's screens) rather than replacing it,
    // so unsaved changes need no question first.
    virtual bool newKeepsDocument() const { return false; }

    std::filesystem::path path; // the open file; empty = untitled
};

// Files under `root` whose names end with `ext`, sorted.
std::vector<std::filesystem::path> listFiles(const std::filesystem::path& root, std::string_view ext);
// A file's name without the tool's extension ("ruin" for "ruin.stamp.json").
std::string baseName(const std::filesystem::path& file, std::string_view ext);
// A new-file name: letters, digits, _ and -, with '/' between folders; no empty parts.
bool validNewName(const std::string& name);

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
