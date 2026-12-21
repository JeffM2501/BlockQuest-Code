#pragma once
// The Achievements tab (Stage 15 milestone 12; docs/TOOLS_EDITOR.md, docs/ACHIEVEMENTS.md): an
// achievements file's categories and achievements (assets/data/achievements/*.json). Pick a
// category, then an achievement: its name and text, points, kind, what it counts (`of`), how
// many and its title. Shows what the game would refuse the file for.
#include "EditorTool.h"

#include "bq/edit/AchievementDocument.h"

#include <string>
#include <vector>

namespace bq::editor
{

class AchievementTool final : public DocumentTool<edit::AchievementDocument>
{
public:
    AchievementTool(const GameContent& content, vfs::AssetSystem& assets);
    const char* name() const override { return "Achievements"; }
    const char* extension() const override { return ".json"; }
    std::filesystem::path folder(const vfs::WorkspacePaths& p) const override { return p.assetsRoot / "data" / "achievements"; }
    std::filesystem::path suggestedPath(const vfs::WorkspacePaths& p) const override { return folder(p) / "achievements.json"; }
    const char* newKind() const override { return "achievements file"; }
    std::vector<std::filesystem::path> newTemplates(const vfs::WorkspacePaths&) const override { return {}; } // ids are global
    void newDocument() override;
    std::string openFile(const std::filesystem::path& file) override;
    std::string saveFile(const std::filesystem::path& file) override;
    void drawPanels(EditorContext& ctx) override;
    bool usesScene() const override { return false; }
    void applyOptions(const CommandLine& cli) override; // --achievement ID

    const std::vector<std::string>& problems(); // as of the last edit
    std::string selected, category;

private:
    std::string selfName() const;

    const GameContent* content;
    vfs::AssetSystem* m_assets;
    std::string m_openedFrom;
    std::vector<std::string> m_problems;
    u64 m_revSeen = ~0ull;
    char m_newId[64] = {};
    char m_newCategory[64] = {};
};

} // namespace bq::editor
