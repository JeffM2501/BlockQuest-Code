#pragma once
// The UI tab (docs/TOOLS_EDITOR.md, docs/GAME_UI.md): the whole game UI at once, the theme
// (assets/ui/theme.json) and every screen (assets/ui/screens/*.json). The middle of the window is
// a live preview drawn by the game's own UI code and renderer at a chosen game resolution: click
// a node to select it, drag it to move it. Panels: the screens and preview settings, the node
// tree, the selected node's fields and the theme (colours, fonts, images, icons, styles). Save
// writes only the files that changed; a running Dev client hot-reloads them.
#include "EditorTool.h"

#include "bq/edit/UiDocument.h"
#include "bq/ui/Ui.h"

#include <map>
#include <set>
#include <string>
#include <vector>

struct SDL_Process;

namespace bq::editor
{

class UiTool final : public DocumentTool<edit::UiDocument>
{
public:
    explicit UiTool(vfs::AssetSystem& assets);
    const char* name() const override { return "UI"; }
    const char* extension() const override { return "theme.json"; }
    std::filesystem::path folder(const vfs::WorkspacePaths& p) const override { return p.assetsRoot / "ui"; }
    std::filesystem::path suggestedPath(const vfs::WorkspacePaths& p) const override { return folder(p) / "theme.json"; }
    // New = read the UI from disk again (there is only one UI).
    void newDocument() override;
    // New makes a screen (screens/<name>.json) in the open UI, blank or a copy of another screen,
    // and writes only that file.
    const char* newKind() const override { return "screen"; }
    std::filesystem::path newFilePath(const vfs::WorkspacePaths& p, const std::string& name) const override
    {
        return folder(p) / "screens" / (name + ".json");
    }
    std::vector<std::filesystem::path> newTemplates(const vfs::WorkspacePaths& p) const override { return listFiles(folder(p) / "screens", ".json"); }
    std::string createFile(const std::filesystem::path& file, const std::filesystem::path& from) override;
    bool newKeepsDocument() const override { return true; }
    size_t changedFilesCount() const { return doc.changedFiles().size(); }
    std::string openFile(const std::filesystem::path& file) override;
    std::string saveFile(const std::filesystem::path& file) override; // every changed file
    void drawPanels(EditorContext& ctx) override;
    void drawViewport(EditorContext& ctx) override;
    void applyOptions(const CommandLine& cli) override; // --ui-screen NAME, --ui-select ID
    bool usesScene() const override { return false; }
    const ui::DrawList* uiDrawList() const override { return m_uiReady ? &m_draw : nullptr; }
    const ui::Atlas* uiAtlas() const override { return m_uiReady ? &m_uiAtlasRef() : nullptr; }

    // Headless use (the self-test): the selected screen and the preview's last error.
    std::string screenFile;
    const std::string& previewError() const { return m_uiError; }
    bool syncPreview(); // rebuilds the game UI from the document; false with previewError()

private:
    const ui::Atlas& m_uiAtlasRef() const { return const_cast<ui::Ui&>(m_ui).atlas(); }
    std::string loadFolder(const std::filesystem::path& uiDir);
    std::string screenName(const std::string& file) const; // its "name" (what ui::Ui calls it)
    ui::Node* previewNode(const edit::NodePath& path);
    edit::NodePath pathOf(const ui::Node* n) const;
    bool movable(const edit::NodePath& path) const; // placed by anchor + offset (not by a stack)
    void select(const std::string& file, edit::NodePath path);

    void drawScreensPanel();
    void drawTreePanel();
    void drawTreeNode(const edit::UiJson& n, edit::NodePath& path);
    void nodeMenu(const edit::NodePath& path);
    void drawNodePanel();
    void drawThemePanel();
    void drawStyleEditor(const std::string& name);
    void shortcuts(bool canvasHovered);
    void pasteNode(const edit::NodePath& parent, int index);
    // Sample data: the client's screens filled with its --ui-screenshot sample state (Client
    // --ui-dump), read from cache/editor/ui_sample. Bound containers that are empty in the files
    // (the bag, chat lines) get the sample's children in the preview, so windows have their size.
    void loadSamples();
    void refreshSamples(EditorContext& ctx); // runs the client in the background
    void pollSamples();
    void graftSamples(ui::Node& root);
    std::filesystem::path sampleDir() const;

    vfs::AssetSystem* m_assets;
    std::filesystem::path m_dir; // assets/ui
    ui::Ui m_ui;
    ui::DrawList m_draw;
    bool m_uiReady = false;
    std::string m_uiError;
    // What the preview was built from, to rebuild only what changed.
    u64 m_builtRev = ~0ull;
    std::string m_builtTheme;
    std::map<std::string, std::string> m_builtScreens;
    std::string m_builtFor; // selection + options the visibility pass used
    double m_themeReloadAt = 0.0;

    // Selection: a node of screenFile (m_hasSel), and the theme style being edited.
    edit::NodePath m_sel;
    bool m_hasSel = false;
    bool m_scrollTreeToSel = false;
    std::string m_style;
    std::string m_newName;

    // Preview.
    int m_res = 2;            // index into the resolution list
    float m_scaleOverride = 0.0f; // 0: the game's rule (height / 1080, quarter steps, 1..2)
    bool m_showHidden = true; // draw nodes that start hidden ("visible": false)
    bool m_outlines = false;  // outline every node
    bool m_interact = false;  // feed the mouse to the UI (hover, presses, window drags)
    std::set<std::string> m_under; // other screens shown under the selected one (by file)
    float m_backdrop[3] = {0.20f, 0.24f, 0.22f};
    glm::vec2 m_canvasPos{0.0f}, m_canvasSize{0.0f};
    float m_toScreen = 1.0f; // logical UI pixels -> window pixels
    float m_zoom = 1.0f;     // 1 = fit the view (mouse wheel)
    glm::vec2 m_pan{0.0f};   // canvas moved from the middle (middle button drag)
    ui::Node* m_hover = nullptr;
    // Dragging the selected node in the preview.
    bool m_dragging = false;
    glm::vec2 m_dragStartMouse{0.0f}, m_dragStartOffset{0.0f};
    std::string m_iconFilter;
    bool m_useSamples = true;
    std::map<std::string, std::unique_ptr<ui::Node>> m_samples; // by screen name
    SDL_Process* m_sampleProc = nullptr;
    std::string m_sampleStatus;
    bool m_sampleTried = false;
    EditorContext* m_ctxForSamples = nullptr; // this frame's, for the Refresh button
};

} // namespace bq::editor
