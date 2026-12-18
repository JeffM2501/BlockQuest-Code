#include <doctest.h>

#include "bq/core/CommandLine.h"
#include "bq/edit/TableDocument.h"
#include "bq/game/GameContent.h"
#include "bq/vfs/AssetSystem.h"

using namespace bq;
using namespace bq::edit;

TEST_CASE("TableDocument: spawn table editing, undo/redo and roundtrip")
{
    TableDocument d;
    d.newFile("spawn_tables");
    CHECK(!d.dirty());
    CHECK(d.primaryArrayKey() == "spawn_tables");
    CHECK(d.rowCount("spawn_tables") == 1);
    CHECK(d.rowLabel("spawn_tables", 0) == "new_spawn");

    CHECK(d.setRowField("spawn_tables", 0, "id", "forest_wolves"));
    CHECK(d.dirty());
    CHECK(d.rowLabel("spawn_tables", 0) == "forest_wolves");

    CHECK(d.duplicateRow("spawn_tables", 0));
    CHECK(d.rowCount("spawn_tables") == 2);
    CHECK(d.rowLabel("spawn_tables", 1) == "forest_wolves_copy");

    CHECK(d.moveRow("spawn_tables", 1, -1));
    CHECK(d.rowLabel("spawn_tables", 0) == "forest_wolves_copy");

    CHECK(d.removeRow("spawn_tables", 0));
    CHECK(d.rowCount("spawn_tables") == 1);
    CHECK(d.rowLabel("spawn_tables", 0) == "forest_wolves");

    // Undo back to clean state
    while (d.canUndo()) CHECK(d.undo());
    CHECK(!d.dirty());
    CHECK(d.rowLabel("spawn_tables", 0) == "new_spawn");

    // Redo one step and save/reload
    CHECK(d.redo());
    CHECK(d.rowLabel("spawn_tables", 0) == "forest_wolves");
    const std::string saved = d.save();
    TableDocument d2;
    std::string err;
    REQUIRE(d2.load(saved, &err));
    CHECK(d2.rowCount("spawn_tables") == 1);
    CHECK(d2.rowLabel("spawn_tables", 0) == "forest_wolves");
}

TEST_CASE("TableDocument: validates spawn tables and shipped data tables")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}, nullptr, vfs::AssetMode::Loose));
    std::string err;
    auto content = loadGameContent(assets.vfs, &err);
    REQUIRE(content.has_value());

    // Shipped tables load and validate cleanly
    for (const char* path : {
             "assets:/data/spawns/spawns.json",
             "assets:/data/loot/creatures.json",
             "assets:/data/vendors/vendors.json",
             "assets:/data/factions/factions.json",
             "assets:/data/game.json",
         })
    {
        auto text = assets.vfs.readText(path);
        REQUIRE(text.has_value());
        TableDocument d;
        REQUIRE(d.load(*text, &err));
        std::vector<std::string> errors;
        CAPTURE(path);
        const bool ok = d.validate(&*content, path, errors);
        if (!errors.empty()) INFO("first error: " << errors.front());
        CHECK(ok);
        CHECK(errors.empty());
    }

    // Invalid spawn table cases are caught
    TableDocument bad;
    bad.newFile("spawn_tables");
    std::vector<std::string> errors;
    CHECK(bad.validate(&*content, "", errors));

    bad.setRowField("spawn_tables", 0, "count", TableJson::array({0, 20}));
    CHECK(!bad.validate(&*content, "", errors));
    CHECK(!errors.empty());

    bad.undo();
    bad.setRowField("spawn_tables", 0, "entries", TableJson::array({TableJson{{"creature", "no_such_creature"}, {"weight", 1}}}));
    CHECK(!bad.validate(&*content, "", errors));
    CHECK(!errors.empty());
}
