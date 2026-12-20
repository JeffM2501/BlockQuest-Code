#pragma once
// The Classes tab (Stage 14 milestone 11; docs/TOOLS_EDITOR.md, docs/CLASSES_AND_ABILITIES.md):
// a classes file's classes, kits and talent trees (assets/data/classes/*.json), or a sets file's
// gear sets (assets/data/items/sets.json). Pick a section and an entry; edit its names, numbers,
// stat maps and lists, a talent's keystone script, a set's bonuses. Shows what the game would
// refuse the file for, and whether each script it names is there.
#include "EditorTool.h"

#include "bq/edit/ClassesDocument.h"

#include <string>
#include <vector>

namespace bq::editor
{

class ClassesTool final : public DocumentTool<edit::ClassesDocument>
{
public:
    ClassesTool(const GameContent& content, vfs::AssetSystem& assets);
    const char* name() const override { return "Classes"; }
    const char* extension() const override { return ".json"; }
    std::filesystem::path folder(const vfs::WorkspacePaths& p) const override { return p.assetsRoot / "data" / "classes"; }
    std::filesystem::path suggestedPath(const vfs::WorkspacePaths& p) const override { return folder(p) / "new_classes.json"; }
    const char* newKind() const override { return "classes file"; }
    std::vector<std::filesystem::path> newTemplates(const vfs::WorkspacePaths&) const override { return {}; } // ids are global
    void newDocument() override;
    std::string openFile(const std::filesystem::path& file) override;
    std::string saveFile(const std::filesystem::path& file) override;
    void drawPanels(EditorContext& ctx) override;
    bool usesScene() const override { return false; }
    void applyOptions(const CommandLine& cli) override; // --class-entry ID

    const std::vector<std::string>& problems(); // as of the last edit
    edit::ClassSection section = edit::ClassSection::Classes;
    std::string selected;

private:
    std::string selfName() const;
    void drawList();
    void drawEntry();

    const GameContent* content;
    vfs::AssetSystem* m_assets;
    std::string m_openedFrom;
    std::vector<std::string> m_problems;
    u64 m_revSeen = ~0ull;
    char m_filter[64] = {};
    char m_newId[64] = {};
    int m_newRow = 1;
    std::string m_newStat;
    std::string m_jsonKey, m_jsonText; // the list or map being edited as text
};

} // namespace bq::editor
