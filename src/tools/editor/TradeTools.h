#pragma once
// The Market and Vendors tabs (Stage 13 milestone 12; docs/TOOLS_EDITOR.md, docs/SOCIAL.md).
// Market: the NPC market's basket (assets/data/market/*.json), each entry's item, lot and daily
// volume, with its value and its reference price to start. Vendors: a vendors file's stores
// (assets/data/vendors/*.json) and their trade terms (sell rate, markup, what they prefer and
// pay for it). Both show what the game would refuse the file for.
#include "EditorTool.h"

#include "bq/edit/TradeDocuments.h"

#include <string>
#include <vector>

namespace bq::editor
{

class MarketTool final : public DocumentTool<edit::BasketDocument>
{
public:
    explicit MarketTool(const GameContent& content);
    const char* name() const override { return "Market"; }
    const char* extension() const override { return ".json"; }
    std::filesystem::path folder(const vfs::WorkspacePaths& p) const override { return p.assetsRoot / "data" / "market"; }
    std::filesystem::path suggestedPath(const vfs::WorkspacePaths& p) const override { return folder(p) / "npc_market.json"; }
    const char* newKind() const override { return "basket"; }
    void newDocument() override;
    std::string openFile(const std::filesystem::path& file) override;
    std::string saveFile(const std::filesystem::path& file) override;
    void drawPanels(EditorContext& ctx) override;
    bool usesScene() const override { return false; }

    const std::vector<std::string>& problems(); // as of the last edit
    // Stack items and parts (with a material), what an entry can be.
    std::vector<std::string> itemOptions() const;
    int selected = -1;

private:
    const GameContent* content;
    std::vector<std::string> m_problems;
    u64 m_revSeen = ~0ull;
    std::string m_newItem, m_newVariant;
};

class VendorTool final : public DocumentTool<edit::VendorDocument>
{
public:
    VendorTool(const GameContent& content, vfs::AssetSystem& assets);
    const char* name() const override { return "Vendors"; }
    const char* extension() const override { return ".json"; }
    std::filesystem::path folder(const vfs::WorkspacePaths& p) const override { return p.assetsRoot / "data" / "vendors"; }
    std::filesystem::path suggestedPath(const vfs::WorkspacePaths& p) const override { return folder(p) / "vendors.json"; }
    const char* newKind() const override { return "vendors file"; }
    std::vector<std::filesystem::path> newTemplates(const vfs::WorkspacePaths&) const override { return {}; } // ids are global
    void newDocument() override;
    std::string openFile(const std::filesystem::path& file) override;
    std::string saveFile(const std::filesystem::path& file) override;
    void drawPanels(EditorContext& ctx) override;
    bool usesScene() const override { return false; }
    void applyOptions(const CommandLine& cli) override; // --vendor ID

    const std::vector<std::string>& problems();
    std::string selected;

private:
    std::string selfName() const; // this file's assets:/ name (or the one it was opened from)

    const GameContent* content;
    vfs::AssetSystem* m_assets;
    std::string m_openedFrom;
    std::vector<std::string> m_problems;
    u64 m_revSeen = ~0ull;
};

} // namespace bq::editor
