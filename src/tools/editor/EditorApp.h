#pragma once
// The BlockQuest Editor (Stage 7, docs/TOOLS_EDITOR.md): one window with Stamp, Model,
// Animation, VFX, Town and UI tabs over the client's renderer, ImGui docking for the panels.
#include "Gizmo.h"
#include "Tools.h"

#include "bq/core/CommandLine.h"
#include "bq/game/GameContent.h"
#include "bq/vfs/AssetSystem.h"
#include "gpu/Renderer.h"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

struct SDL_Window;
union SDL_Event;

namespace bq::editor
{

class EditorApp
{
public:
    explicit EditorApp(CommandLine cli) : m_cli(std::move(cli)) {}
    int run();

private:
    bool initContent();
    bool initWindow();
    void shutdown();
    void frame(float dt);
    void handleEvent(const SDL_Event& ev);
    void cameraInput(float dt);
    void drawMenu();
    void drawFiles();
    void drawStatus();
    void drawModals();
    void drawGrid(const glm::mat4& viewProj, glm::vec2 size);
    client::FrameView buildFrameView(glm::vec2 size);

    EditorTool& tool() { return *m_tools[m_active]; }
    // Runs `action` now, or after asking about unsaved changes in the active tool.
    void guarded(std::function<void()> action);
    void newDocument();
    void openNewDialog();   // the New <kind> dialog for the active tab
    void openDuplicateDialog(const std::filesystem::path& source);
    void createFile(const std::filesystem::path& file, const std::filesystem::path& from);
    void frameOpened();     // camera on a just-opened document
    void openFile(const std::filesystem::path& file);
    bool save(bool saveAs);
    void requestQuit();
    void setStatus(std::string s);
    void addRecent(const std::filesystem::path& file);
    void loadRecent();
    void saveRecent() const;

    CommandLine m_cli;
    vfs::AssetSystem m_assets;
    std::optional<GameContent> m_content;
    SDL_Window* m_window = nullptr;
    bool m_sdlReady = false, m_imguiReady = false;
    client::Renderer m_renderer;
    client::ViewCamera m_camera;
    Gizmo m_gizmo;
    EditorTextures m_textures;
    std::vector<std::unique_ptr<EditorTool>> m_tools;
    size_t m_active = 0;
    size_t m_sceneTool = SIZE_MAX; // the tab whose meshes the renderer holds
    bool m_running = true;
    std::string m_iniPath;

    std::function<void()> m_pending; // waits for the unsaved-changes answer
    bool m_askUnsaved = false, m_askSaveAs = false, m_quitAfterSave = false;
    size_t m_tabShown = ~size_t(0); // the tab the tab bar shows; differs from m_active after openFile
    bool m_layoutChecked = false, m_resetLayout = false;
    void defaultLayout(unsigned dockspace, bool force);
    void dockNewWindows(unsigned dockspace);
    bool m_newWindowsDocked = false;
    char m_saveAsName[260] = {};
    bool m_askNew = false;
    bool m_newIsDuplicate = false;
    char m_newName[128] = {};
    int m_newFrom = -1; // index into m_newTemplates, -1 = blank
    std::vector<std::filesystem::path> m_newTemplates;
    std::string m_status = "Ready";
    std::vector<std::string> m_recent;
    bool m_mouseLeftClicked = false;
    glm::vec4 m_viewRect{0.0f}; // the dock space's free middle (x, y, w, h)
};

// --dump FILE, --import and --selftest (no window).
int dumpAsset(const std::string& file);
// --import IN.json --out OUT.bqmodel: a model from parseModelJson text (docs/TOOLS_EDITOR.md).
int importModel(const std::string& in, const std::string& out);
int runSelfTest(const GameContent& content, const vfs::WorkspacePaths& paths);

} // namespace bq::editor
