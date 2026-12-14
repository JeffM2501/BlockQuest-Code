#pragma once
// The Quests tab (docs/QUESTS.md, docs/TOOLS_EDITOR.md): an assets/data/quests/*.json file's
// quests, each with its giver (an NPC, a mob, a block, an item or an organization, picked from
// the game's own lists), turn-in, texts, objectives, rewards (with reputation and a choice of
// rewards), conditions (standing, time limit, bounty contract) and the file's chains; a preview of
// the dialog a player would see; and the problems the game would refuse the file for, checked
// against the game's other quest files, factions, dialogue and rumors.
#include "EditorTool.h"

#include "bq/edit/QuestDocument.h"

#include <string>
#include <vector>

namespace bq::editor
{

class QuestTool final : public DocumentTool<edit::QuestDocument>
{
public:
    QuestTool(const GameContent& content, const vfs::WorkspacePaths& paths);
    const char* name() const override { return "Quests"; }
    const char* extension() const override { return ".json"; }
    std::filesystem::path folder(const vfs::WorkspacePaths& p) const override { return p.assetsRoot / "data" / "quests"; }
    std::filesystem::path suggestedPath(const vfs::WorkspacePaths& p) const override { return folder(p) / "new_quests.json"; }
    void newDocument() override;
    const char* newKind() const override { return "quest file"; }
    // No copies: quest ids are global, a copied file would repeat every one of them.
    std::vector<std::filesystem::path> newTemplates(const vfs::WorkspacePaths&) const override { return {}; }
    void nameNew(const std::string& id) override; // its first quest is <id>
    std::string openFile(const std::filesystem::path& file) override;
    std::string saveFile(const std::filesystem::path& file) override;
    void drawPanels(EditorContext& ctx) override;
    void drawViewport(EditorContext& ctx) override;
    bool usesScene() const override { return false; }
    void applyOptions(const CommandLine& cli) override; // --quest ID

    // Headless (self-test) access.
    bool selectQuest(const std::string& id);
    const std::string& selected() const { return m_selected; }
    // What the game would refuse this file for (empty = it loads), as of the last edit.
    const std::vector<std::string>& problems();
    // The game's quests outside this file (what "requires" and duplicate ids check against).
    std::vector<QuestDef> otherQuests() const;
    // The ids a giver, turn-in or objective of this kind can name.
    std::vector<std::string> sourceIds(QuestSourceKind kind) const;
    std::vector<std::string> objectiveIds(ObjectiveKind kind) const;
    // Stage 11: factions players have a standing with (reputation rewards, requires_standing).
    std::vector<std::string> reputationFactions() const;

private:
    void refresh();
    // "assets:/data/quests/x.json" for the open file. A file outside the assets (a copy somewhere
    // else) stands for the one it was opened from.
    std::string sourceName() const;
    std::string vfsName(const std::filesystem::path& file) const;
    void drawListPanel(EditorContext& ctx);
    void drawQuestPanel(EditorContext& ctx);
    void drawProblemsPanel();
    void drawChainsPanel();
    void drawPreview();

    const GameContent* content;
    vfs::WorkspacePaths m_paths;
    std::string m_selected, m_openedFrom;
    std::vector<std::string> m_problems;
    u64 m_revSeen = ~0ull;
    char m_filter[64] = {};
    std::string m_idEdit, m_idFor;
};

} // namespace bq::editor
