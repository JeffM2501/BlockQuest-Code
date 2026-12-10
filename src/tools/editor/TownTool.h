#pragma once
// The Town tab (docs/TOWNS.md, docs/TOOLS_EDITOR.md): one town type
// (assets/data/towns/types/<id>.town.json) with every field, and a live layout of the definition
// being edited: the game's own planner runs its Lua script on real terrain for a seed, and a 2D
// map shows the parts by district, roads, the square it must stay inside and where visitors
// arrive, with the script's log and any district the layout missed. "Test in game" starts an
// offline client where every town is this type (--only-town).
#include "EditorTool.h"

#include "bq/edit/TownDocument.h"
#include "bq/worldgen/TownLife.h"
#include "bq/worldgen/TownPlanner.h"
#include "bq/worldgen/WorldGenData.h"
#include "bq/worldgen/WorldGenerator.h"

#include <memory>
#include <string>
#include <vector>

namespace bq::editor
{

class TownTool final : public DocumentTool<edit::TownDocument>
{
public:
    explicit TownTool(const GameContent& content);
    ~TownTool() override;
    const char* name() const override { return "Town"; }
    const char* extension() const override { return ".town.json"; }
    std::filesystem::path folder(const vfs::WorkspacePaths& p) const override { return p.assetsRoot / "data" / "towns" / "types"; }
    std::filesystem::path suggestedPath(const vfs::WorkspacePaths& p) const override { return folder(p) / "new_town.town.json"; }
    void newDocument() override;
    const char* newKind() const override { return "town type"; }
    void nameNew(const std::string& id) override; // its "id" and a "name" from it
    std::string openFile(const std::filesystem::path& file) override;
    std::string saveFile(const std::filesystem::path& file) override;
    void drawPanels(EditorContext& ctx) override;
    void applyOptions(const CommandLine& cli) override; // --seed N, --layout (find a site at once)

    // Layout (also headless, for the self-test). Both rebuild the preview world from the
    // definition being edited; false with problems() when it doesn't validate or nothing fits.
    // The nearest site the game itself would found within searchRadius of the centre:
    bool findSite();
    // A layout centred exactly on (centerX, centerZ), skipping the site rules (biome, relief):
    bool layOutHere();
    const TownPlan* plan() const { return m_plan.get(); }
    const TownLife& life() const { return m_life; } // where its townsfolk would walk
    const std::vector<std::string>& problems() const { return m_problems; }
    std::vector<std::string> missingDistricts() const; // required districts the layout has none of

    u64 seed = 1337;
    i32 centerX = 0, centerZ = 0;
    i32 searchRadius = 4096; // metres
    bool anyBiome = false;   // found it in every biome (as --only-town does)
    double layoutMs = 0.0;

private:
    bool rebuild(); // the preview world for the edited definition
    void clearLayout();
    void computeTerrain();
    void testInGame(EditorContext& ctx);
    void drawTypePanel(EditorContext& ctx);
    void drawLayoutPanel(EditorContext& ctx);
    void drawMap();

    const GameContent* content;
    std::unique_ptr<WorldGenData> m_data;     // content's worldgen with only the edited town type
    std::unique_ptr<WorldGenerator> m_gen;    // holds the planner; parts point into its caches
    std::shared_ptr<const TownPlan> m_plan;
    std::vector<std::string> m_problems;
    // Terrain under the map: surface heights every m_cell metres over the plan's square.
    std::vector<float> m_heights;
    i32 m_cell = 2, m_gridX = 0, m_gridZ = 0, m_gridW = 0, m_gridH = 0;
    float m_lo = 0.0f, m_hi = 1.0f;
    bool m_showTerrain = true;
    TownLife m_life;            // the townsfolk graph of the layout (drawn on the map)
    bool m_showFolk = true;
    // Map view: world point at the canvas centre and pixels per metre.
    float m_viewX = 0.0f, m_viewZ = 0.0f, m_zoom = 2.0f;
    bool m_autoLayout = true; // lay out again after each edit
    bool m_lastFind = true;   // the last layout was findSite (else layOutHere)
    u64 m_laidOutRev = ~0ull;
    char m_params[8192] = {};
    u64 m_paramsRev = ~0ull;
    std::string m_paramsError;
    std::vector<std::string> m_sampleNames; // names the style gives, for the Town type panel
    u64 m_sampleRev = ~0ull;
};

} // namespace bq::editor
