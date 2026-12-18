#pragma once
// The Tables tab (docs/TOOLS_EDITOR.md): edits assets/data/spawns/*.json and all other
// assets/data/**/*.json tables and config files (loot_tables, vendors, creatures, abilities,
// statuses, classes, items, blocks, factions, skills, dungeons, worldgen, game.json, ...).
#include "EditorTool.h"

#include "bq/edit/TableDocument.h"

#include <string>
#include <vector>

namespace bq::editor
{

class TableTool final : public DocumentTool<edit::TableDocument>
{
public:
    TableTool(const GameContent& content, const vfs::WorkspacePaths& paths);
    const char* name() const override { return "Tables"; }
    const char* extension() const override { return ".json"; }
    std::filesystem::path folder(const vfs::WorkspacePaths& p) const override { return p.assetsRoot / "data"; }
    std::filesystem::path suggestedPath(const vfs::WorkspacePaths& p) const override { return folder(p) / "spawns" / "new_spawns.json"; }
    void newDocument() override;
    const char* newKind() const override { return "table file"; }
    std::vector<std::filesystem::path> newTemplates(const vfs::WorkspacePaths&) const override { return {}; }
    void nameNew(const std::string& id) override;
    std::string openFile(const std::filesystem::path& file) override;
    std::string saveFile(const std::filesystem::path& file) override;
    void drawPanels(EditorContext& ctx) override;
    void drawViewport(EditorContext& ctx) override;
    bool usesScene() const override { return false; }
    void applyOptions(const CommandLine& cli) override;

    // Headless (self-test) access.
    bool selectRow(const std::string& id);
    int selectedRow() const { return m_selected; }
    const std::string& activeArrayKey() const { return m_arrayKey; }
    const std::vector<std::string>& problems();

private:
    void refresh();
    void drawRowsPanel();
    void drawEntryPanel(EditorContext& ctx);
    void drawSpawnTableEditor(EditorContext& ctx, const edit::TableJson& row);
    void drawProblemsPanel();
    void drawPreviewPanel(EditorContext& ctx);

    const GameContent* m_content;
    vfs::WorkspacePaths m_paths;
    std::string m_arrayKey;
    int m_selected = 0;
    bool m_editRoot = false;
    std::vector<std::string> m_problems;
    u64 m_revSeen = ~0ull;
    char m_filter[64] = {};
    char m_newFieldName[64] = {};
    int m_newFieldType = 0; // 0=string, 1=int, 2=float, 3=bool, 4=array, 5=object
};

} // namespace bq::editor
