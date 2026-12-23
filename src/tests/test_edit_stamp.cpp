#include <doctest.h>

#include "TestWorld.h"

#include "bq/core/CommandLine.h"
#include "bq/edit/StampDocument.h"
#include "bq/edit/StampPreview.h"
#include "bq/game/GameContent.h"
#include "bq/vfs/AssetSystem.h"
#include "bq/vfs/MemoryFileSource.h"
#include "bq/worldgen/StampLibrary.h"
#include "bq/worldgen/WorldGenerator.h"

using namespace bq;
using namespace bq::edit;

namespace
{

struct Fixture
{
    test::TestWorld w{false};
    MaterialId stone = *w.blocks.find("stone");
    MaterialId planks = *w.blocks.find("planks");
    MaterialId log = *w.blocks.find("log");
};

Voxel ramp(MaterialId m, Orientation o) { return Voxel::make(m, VoxelShape::Ramp, HeightLevel::Full, o); }
Voxel outer(MaterialId m, Orientation o) { return Voxel::make(m, VoxelShape::OuterCorner, HeightLevel::Full, o); }

} // namespace

TEST_CASE("Stamp document: brushes change voxels and undo restores them")
{
    Fixture f;
    StampDocument d(f.w.blocks);
    d.newStamp("test_hut", {6, 4, 5});
    CHECK(d.at({0, 0, 0}) == kStampKeepVoxel);
    CHECK(!d.dirty());

    CHECK(d.setVoxel({1, 0, 1}, Voxel::make(f.stone)));
    CHECK(!d.setVoxel({1, 0, 1}, Voxel::make(f.stone))); // no change, no undo point
    CHECK(!d.setVoxel({9, 0, 0}, Voxel::make(f.stone))); // outside
    CHECK(d.undoCount() == 1);
    CHECK(d.dirty());

    CHECK(d.fillBox({0, 1, 0}, {5, 1, 4}, Voxel::make(f.planks)));
    CHECK(d.at({3, 1, 2}).material() == f.planks);
    CHECK(d.fillBox({5, 3, 4}, {0, 2, 0}, Voxel::air(), true)); // corners in any order, hollow
    CHECK(d.at({0, 2, 0}) == Voxel::air());
    CHECK(d.at({2, 2, 2}) == Voxel::air()); // y = 2 is a face of the box
    CHECK(d.line({0, 0, 0}, {5, 0, 4}, Voxel::make(f.stone)));
    CHECK(d.at({5, 0, 4}).material() == f.stone);
    CHECK(d.at({0, 0, 0}).material() == f.stone);

    // Flood fill stays on its layer and in the 4-connected region.
    StampDocument g(f.w.blocks);
    g.newStamp("fill", {5, 2, 5});
    g.line({2, 0, 0}, {2, 0, 4}, Voxel::make(f.stone)); // a wall splits the layer
    CHECK(g.floodFillLayer({0, 0, 0}, Voxel::make(f.planks)));
    CHECK(g.at({1, 0, 4}).material() == f.planks);
    CHECK(g.at({3, 0, 0}) == kStampKeepVoxel); // other side of the wall
    CHECK(g.at({0, 1, 0}) == kStampKeepVoxel); // other layer

    // Undo walks back every edit, redo replays them.
    const auto after = d.state().body.voxels;
    while (d.canUndo()) d.undo();
    CHECK(d.at({1, 0, 1}) == kStampKeepVoxel);
    CHECK(!d.dirty());
    while (d.canRedo()) d.redo();
    CHECK(d.state().body.voxels == after);
    // A new edit after undo drops the redo history.
    d.undo();
    d.setVoxel({0, 3, 0}, Voxel::make(f.stone));
    CHECK(!d.canRedo());
}

TEST_CASE("Stamp document: merged edits share one undo point")
{
    Fixture f;
    StampDocument d(f.w.blocks);
    d.newStamp("m", {4, 4, 4});
    StampMeta meta = d.state().meta;
    for (int i = 0; i < 5; ++i)
    {
        meta.blend.levelingRadius = i;
        d.setMeta(meta, 42);
    }
    CHECK(d.undoCount() == 1);
    d.breakMerge();
    meta.blend.levelingRadius = 9;
    d.setMeta(meta, 42);
    CHECK(d.undoCount() == 2);
    d.undo();
    CHECK(d.state().meta.blend.levelingRadius == 4);
}

TEST_CASE("Voxel rotation and mirroring turn ramps and corners correctly")
{
    Fixture f;
    using enum Orientation;
    CHECK(rotateVoxel(ramp(f.stone, North), 1).orientation() == East);
    CHECK(rotateVoxel(ramp(f.stone, West), 1).orientation() == North);
    CHECK(rotateVoxel(ramp(f.stone, North), -1).orientation() == West);
    CHECK(rotateVoxel(Voxel::make(f.stone), 1) == Voxel::make(f.stone));
    CHECK(rotateVoxel(kStampKeepVoxel, 1) == kStampKeepVoxel);
    CHECK(mirrorVoxel(ramp(f.stone, East), true).orientation() == West);
    CHECK(mirrorVoxel(ramp(f.stone, North), true).orientation() == North);
    CHECK(mirrorVoxel(ramp(f.stone, North), false).orientation() == South);
    // Outer corner N = the north-east corner is high; across x it becomes north-west (W).
    CHECK(mirrorVoxel(outer(f.stone, North), true).orientation() == West);
    CHECK(mirrorVoxel(outer(f.stone, East), true).orientation() == South);
    CHECK(mirrorVoxel(outer(f.stone, North), false).orientation() == East);
    // Mirroring twice is the identity; rotating four times too.
    for (Orientation o : {North, East, South, West})
    {
        CHECK(mirrorVoxel(mirrorVoxel(outer(f.stone, o), true), true).orientation() == o);
        CHECK(rotateVoxel(ramp(f.stone, o), 4).orientation() == o);
    }
}

TEST_CASE("Stamp regions: copy, cut, paste, rotate and mirror carry voxels and markers")
{
    Fixture f;
    StampDocument d(f.w.blocks);
    d.newStamp("r", {8, 3, 8});
    d.setVoxel({1, 0, 1}, Voxel::make(f.stone));
    d.setVoxel({2, 0, 1}, ramp(f.planks, Orientation::North));
    d.addMarker({StampMarkerType::LootChest, {1, 1, 1}, "chest"});

    StampClipboard c = d.copy({1, 0, 1}, {2, 1, 1}); // 2 x 2 x 1
    CHECK(c.size == glm::ivec3(2, 2, 1));
    REQUIRE(c.markers.size() == 1);
    CHECK(c.markers[0].pos == glm::ivec3(0, 1, 0));

    // Rotated clockwise: the 2-wide row becomes a 2-deep column; the ramp now rises east.
    const StampClipboard r = rotateClipboard(c, 1);
    CHECK(r.size == glm::ivec3(1, 2, 2));
    CHECK(r.voxels[0].material() == f.stone);            // (0,0,0)
    CHECK(r.voxels[1].orientation() == Orientation::East); // (0,0,1)
    CHECK(rotateClipboard(c, 4).voxels == c.voxels);

    const StampClipboard m = mirrorClipboard(c, true);
    CHECK(m.voxels[0].material() == f.planks);
    CHECK(m.voxels[1].material() == f.stone);

    CHECK(d.paste(r, {5, 0, 5}));
    CHECK(d.at({5, 0, 5}).material() == f.stone);
    CHECK(d.at({5, 0, 6}).orientation() == Orientation::East);
    CHECK(d.state().meta.markers.size() == 2);
    CHECK(d.state().meta.markers[1].pos == glm::ivec3(5, 1, 5));
    // Keep cells don't overwrite when pasting with skipKeep.
    d.setVoxel({5, 1, 6}, Voxel::make(f.log));
    d.paste(r, {5, 0, 5});
    CHECK(d.at({5, 1, 6}).material() == f.log);

    StampClipboard cut;
    CHECK(d.cut({1, 0, 1}, {2, 1, 1}, cut));
    CHECK(d.at({1, 0, 1}) == kStampKeepVoxel);
    CHECK(d.state().meta.markers.size() == 2); // the chest went with the cut; two pasted copies stay
    CHECK(cut.voxels == c.voxels);
}

TEST_CASE("Stamp resize shifts voxels, markers, anchor and drops what falls outside")
{
    Fixture f;
    StampDocument d(f.w.blocks);
    d.newStamp("s", {4, 2, 4});
    d.setVoxel({0, 0, 0}, Voxel::make(f.stone));
    d.setVoxel({3, 0, 3}, Voxel::make(f.planks));
    d.addMarker({StampMarkerType::Custom, {3, 1, 3}, "far"});
    CHECK(d.resize({6, 2, 6}, {2, 0, 2}));
    CHECK(d.size() == glm::ivec3(6, 2, 6));
    CHECK(d.state().meta.size == glm::ivec3(6, 2, 6));
    CHECK(d.at({2, 0, 2}).material() == f.stone);
    CHECK(d.at({5, 0, 5}).material() == f.planks);
    CHECK(d.state().meta.markers[0].pos == glm::ivec3(5, 1, 5));
    CHECK(d.resize({3, 2, 3}));
    CHECK(d.state().meta.markers.empty());
    CHECK(!d.resize({0, 2, 3}));
    CHECK(d.state().meta.anchor.x < 3);
}

TEST_CASE("Stamp save: text layers that load back the same, and a binary body when big")
{
    Fixture f;
    StampDocument d(f.w.blocks);
    d.newStamp("saved", {5, 3, 4});
    d.fillBox({0, 0, 0}, {4, 0, 3}, Voxel::make(f.stone));
    d.fillBox({1, 1, 1}, {3, 1, 2}, Voxel::air());
    d.setVoxel({0, 2, 0}, ramp(f.planks, Orientation::South));
    d.setVoxel({1, 2, 0}, Voxel::make(f.planks, VoxelShape::Partial, HeightLevel::Half));
    d.setVoxel({2, 2, 0}, outer(f.planks, Orientation::West));
    d.addMarker({StampMarkerType::MobSpawn, {2, 1, 1}, "bandits"});
    StampMeta meta = d.state().meta;
    meta.blend.foundationBlock = "cobblestone";
    meta.placement.biomes = {"plains"};
    d.setMeta(meta);
    CHECK(d.validate().empty());

    const auto saved = d.save();
    REQUIRE(saved.error.empty());
    CHECK(!saved.binary());
    CHECK(saved.json.find("\"layers\"") != std::string::npos);
    auto loaded = loadStamp(saved.json, f.w.blocks);
    REQUIRE_MESSAGE(loaded.stamp, loaded.error);
    CHECK(loaded.stamp->body.voxels == d.state().body.voxels);
    CHECK(loaded.stamp->meta.markers.size() == 1);
    CHECK(loaded.stamp->meta.blend.foundationBlock == "cobblestone");

    // Reopening and saving again gives the same text.
    StampDocument again(f.w.blocks);
    REQUIRE(again.open(saved.json).empty());
    CHECK(again.save().json == saved.json);

    // Over the limit (or forced), the voxels go to a body file the game reads through the VFS.
    StampDocument big(f.w.blocks);
    big.newStamp("big", {40, 30, 40}); // 48,000 voxels
    big.fillBox({0, 0, 0}, {39, 0, 39}, Voxel::make(f.stone));
    const auto b = big.save();
    REQUIRE(b.error.empty());
    REQUIRE(b.binary());
    CHECK(b.bodyFile == "big.bqstamp");
    CHECK(b.json.find("\"body_file\"") != std::string::npos);
    CHECK(b.json.find("\"layers\"") == std::string::npos);
    auto mem = std::make_unique<vfs::MemoryFileSource>("test");
    mem->add("stamps/big/big.stamp.json", std::vector<u8>(b.json.begin(), b.json.end()));
    mem->add("stamps/big/big.bqstamp", b.body);
    vfs::Vfs v;
    v.mount("assets", std::move(mem));
    auto lb = loadStamp(b.json, f.w.blocks, &v, "assets:/stamps/big/big.stamp.json");
    REQUIRE_MESSAGE(lb.stamp, lb.error);
    CHECK(lb.stamp->body.voxels == big.state().body.voxels);
}

TEST_CASE("Stamp validation points at voxels a block doesn't allow")
{
    Fixture f;
    StampDocument d(f.w.blocks);
    d.newStamp("v", {3, 2, 3});
    d.setVoxel({1, 0, 2}, ramp(f.log, Orientation::North)); // logs don't allow ramps
    const auto issues = d.validate();
    REQUIRE(!issues.empty());
    CHECK(issues[0].message.find("ramp") != std::string::npos);
    REQUIRE(issues[0].pos);
    CHECK(*issues[0].pos == glm::ivec3(1, 0, 2));
    // Room checks come from the game's own loader.
    StampMeta meta = d.state().meta;
    meta.type = "dungeon_room";
    meta.room = RoomInfo{"lobby", {}};
    d.setVoxel({1, 0, 2}, Voxel::make(f.stone));
    d.setMeta(meta);
    const auto roomIssues = d.validate();
    REQUIRE(!roomIssues.empty());
    CHECK(roomIssues[0].message.find("role") != std::string::npos);
}

TEST_CASE("Stamp validation warns about water that can spill")
{
    Fixture f;
    const MaterialId water = *f.w.blocks.find("water");
    StampDocument d(f.w.blocks);
    // A stone basin (5 x 5, one deep) with a pool of water in the middle: held in on every side.
    d.newStamp("pond", {5, 2, 5});
    d.fillBox({0, 0, 0}, {4, 1, 4}, Voxel::make(f.stone));
    d.fillBox({1, 1, 1}, {3, 1, 3}, Voxel::make(water));
    CHECK(d.validate().empty());
    // Knock a hole in the rim: the water next to it is open to the side.
    d.setVoxel({4, 1, 2}, Voxel::air());
    auto issues = d.validate();
    REQUIRE(issues.size() == 1);
    CHECK(issues[0].message.find("spill") != std::string::npos);
    CHECK(*issues[0].pos == glm::ivec3(3, 1, 2));
    // Water right at the stamp's edge spills into whatever terrain is there.
    d.setVoxel({4, 1, 2}, Voxel::make(f.stone));
    d.setVoxel({0, 1, 2}, Voxel::make(water));
    issues = d.validate();
    REQUIRE(issues.size() == 1);
    CHECK(issues[0].message.find("edge") != std::string::npos);
}

TEST_CASE("Real assets: every shipped stamp opens and saves back the same voxels and settings")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}, nullptr, vfs::AssetMode::Loose));
    std::string err;
    auto content = loadGameContent(assets.vfs, &err);
    REQUIRE_MESSAGE(content, err);
    size_t count = 0;
    for (const auto& path : assets.vfs.list("assets:/stamps"))
    {
        if (!path.ends_with(".stamp.json")) continue;
        ++count;
        auto text = assets.vfs.readText(path);
        REQUIRE(text);
        StampDocument d(content->blockRegistry);
        const auto openErr = d.open(*text, &assets.vfs, path);
        REQUIRE_MESSAGE(openErr.empty(), (path + ": " + openErr));
        const auto saved = d.save();
        REQUIRE_MESSAGE(saved.error.empty(), (path + ": " + saved.error));
        CHECK_MESSAGE(!saved.binary(), path); // all shipped stamps are small enough for text
        auto back = loadStamp(saved.json, content->blockRegistry);
        REQUIRE_MESSAGE(back.stamp, (path + ": " + back.error));
        CHECK_MESSAGE(back.stamp->body.voxels == d.state().body.voxels, path);
        const auto& a = back.stamp->meta;
        const auto& b = d.state().meta;
        CHECK_MESSAGE(a.id == b.id, path);
        CHECK_MESSAGE(a.anchor == b.anchor, path);
        CHECK_MESSAGE(a.markers.size() == b.markers.size(), path);
        CHECK_MESSAGE(a.zones == b.zones, path);
        CHECK_MESSAGE(a.blend.foundationBlock == b.blend.foundationBlock, path);
        CHECK_MESSAGE(a.placement.biomes == b.placement.biomes, path);
        CHECK_MESSAGE(a.room.has_value() == b.room.has_value(), path);
        if (a.room && b.room) CHECK_MESSAGE(a.room->doors.size() == b.room->doors.size(), path);
        for (const auto& issue : d.validate())
            FAIL_CHECK(path << ": " << issue.message);
    }
    CHECK(count >= 10);
}

TEST_CASE("Stamp picking: blocks, faces, the floor and the layer cut-away")
{
    Fixture f;
    StampDocument d(f.w.blocks);
    d.newStamp("pick", {8, 6, 8});
    d.setVoxel({3, 0, 3}, Voxel::make(f.stone));
    d.setVoxel({3, 2, 3}, Voxel::make(f.planks));
    const auto& s = d.state();

    // Straight down onto the column: the top block, entered through its top face.
    StampPick p = pickStamp(s, {3.5f, 20.0f, 3.5f}, {0, -1, 0}, 0, 5);
    REQUIRE(p.hit);
    CHECK(p.voxel);
    CHECK(p.cell == glm::ivec3(3, 2, 3));
    CHECK(p.normal == glm::ivec3(0, 1, 0));
    CHECK(p.place() == glm::ivec3(3, 3, 3));
    // Cut away above layer 1: the planks no longer stop the ray.
    p = pickStamp(s, {3.5f, 20.0f, 3.5f}, {0, -1, 0}, 0, 1);
    CHECK(p.cell == glm::ivec3(3, 0, 3));
    // From the west, level with the stone: its west face.
    p = pickStamp(s, {-5.0f, 0.5f, 3.5f}, {1, 0, 0}, 0, 5);
    REQUIRE(p.voxel);
    CHECK(p.cell == glm::ivec3(3, 0, 3));
    CHECK(p.normal == glm::ivec3(-1, 0, 0));
    CHECK(p.place() == glm::ivec3(2, 0, 3));
    // An empty spot: the floor cell.
    p = pickStamp(s, {6.5f, 10.0f, 1.5f}, {0, -1, 0}, 0, 5);
    REQUIRE(p.hit);
    CHECK(!p.voxel);
    CHECK(p.place() == glm::ivec3(6, 0, 1));
    // Solo layer 2: the floor is layer 2, and only its blocks count.
    p = pickStamp(s, {6.5f, 10.0f, 1.5f}, {0, -1, 0}, 2, 2);
    CHECK(p.place() == glm::ivec3(6, 2, 1));
    // Outside the footprint: nothing.
    CHECK(!pickStamp(s, {20.0f, 10.0f, 20.0f}, {0, -1, 0}, 0, 5).hit);
}

TEST_CASE("Stamp regions turn and mirror in place as one undo step")
{
    Fixture f;
    StampDocument d(f.w.blocks);
    d.newStamp("turn", {6, 2, 6});
    // A 3 x 1 x 2 strip at (1, 0, 1) with a north ramp at its west end, and a marker.
    d.fillBox({1, 0, 1}, {3, 0, 2}, Voxel::make(f.stone));
    d.setVoxel({1, 0, 1}, ramp(f.stone, Orientation::North));
    d.addMarker({StampMarkerType::LootChest, {3, 0, 2}, "chest"});
    const auto before = d.state();

    CHECK(d.transformRegion({1, 0, 1}, {3, 0, 2}, 1));
    // Turned clockwise: now 2 wide (x) by 3 deep (z), min corner kept.
    CHECK(d.at({3, 0, 1}) == kStampKeepVoxel);
    CHECK(d.at({1, 0, 3}) != kStampKeepVoxel);
    CHECK(d.at({2, 0, 1}) == ramp(f.stone, Orientation::East)); // the north ramp now faces east
    REQUIRE(d.state().meta.markers.size() == 1);
    CHECK(d.state().meta.markers[0].pos == glm::ivec3(1, 0, 3));
    d.undo();
    CHECK(d.state().body.voxels == before.body.voxels);
    CHECK(d.state().meta.markers[0].pos == glm::ivec3(3, 0, 2));

    CHECK(d.transformRegion({1, 0, 1}, {3, 0, 2}, 0, 1)); // mirror across x
    CHECK(d.at({3, 0, 1}).shape() == VoxelShape::Ramp);
    CHECK(d.at({1, 0, 1}) == Voxel::make(f.stone));
    CHECK(d.state().meta.markers[0].pos == glm::ivec3(1, 0, 2));
    CHECK(!d.transformRegion({1, 0, 1}, {3, 0, 2}, 4)); // a full turn changes nothing
}

TEST_CASE("Stamp sampler shows the chosen layers with keep cells as air")
{
    Fixture f;
    StampDocument d(f.w.blocks);
    d.newStamp("sample", {40, 3, 4});
    d.setVoxel({0, 0, 0}, Voxel::make(f.stone));
    d.setVoxel({0, 2, 0}, Voxel::make(f.planks));
    StampVoxelSampler all(d.state(), 0, 2), low(d.state(), 0, 1);
    CHECK(all.voxelAt(0, 2, 0) == Voxel::make(f.planks));
    CHECK(low.voxelAt(0, 2, 0) == Voxel::air());
    CHECK(all.voxelAt(1, 0, 0) == Voxel::air()); // keep terrain
    CHECK(all.voxelAt(-1, 0, 0) == Voxel::air());
    CHECK(stampChunks({40, 3, 4}).size() == 2);
}

TEST_CASE("Real assets: terrain preview places a stamp the way the game does, in every rotation")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}, nullptr, vfs::AssetMode::Loose));
    std::string err;
    auto content = loadGameContent(assets.vfs, &err);
    REQUIRE_MESSAGE(content, err);
    const auto text = assets.vfs.readText("assets:/stamps/shrine/shrine.stamp.json");
    REQUIRE(text);
    StampDocument d(content->blockRegistry);
    REQUIRE(d.open(*text, &assets.vfs, "assets:/stamps/shrine/shrine.stamp.json").empty());
    for (int rot = 0; rot < 4; ++rot)
    {
        TerrainPreview tp;
        TerrainPreviewOptions o;
        o.seed = 7;
        o.rotation = rot;
        const auto e = tp.build(d.state(), content->worldgen, content->blockRegistry, o);
        REQUIRE_MESSAGE(e.empty(), e);
        const auto& p = tp.placement();
        CHECK(p.rotation == rot);
        CHECK(!tp.chunks().empty());
        // Every stamp block is in the generated terrain where the placer says it is.
        size_t checked = 0;
        const auto& st = d.state();
        for (i32 y = 0; y < st.body.size.y; ++y)
            for (i32 z = 0; z < st.body.size.z; ++z)
                for (i32 x = 0; x < st.body.size.x; ++x)
                {
                    const Voxel v = d.at({x, y, z});
                    if (v == kStampKeepVoxel || v.isEmpty() || v.shape() != VoxelShape::Full) continue;
                    const glm::ivec3 w = p.toWorld({x, y, z});
                    CHECK(tp.sampler().voxelAt(w.x, w.y, w.z).material() == v.material());
                    ++checked;
                }
        CHECK(checked > 0);
    }
}

TEST_CASE("Stamp blocks: changing height, shape, facing and block of a selection")
{
    Fixture f;
    StampDocument d(f.w.blocks);
    d.newStamp("props", {3, 2, 3});
    d.setVoxel({0, 0, 0}, Voxel::make(f.stone));
    d.setVoxel({1, 0, 0}, Voxel::make(f.stone));
    d.setVoxel({2, 0, 0}, Voxel::make(f.log)); // logs only come in full blocks
    d.setVoxel({0, 1, 0}, Voxel::air());

    // One block: lower it to 50%, then back to 100% (a full block again).
    CHECK(d.changeBlocks({0, 0, 0}, {0, 0, 0}, {.height = HeightLevel::Half}));
    CHECK(d.at({0, 0, 0}) == Voxel::make(f.stone, VoxelShape::Partial, HeightLevel::Half));
    BlockSummary one = d.summarize({0, 0, 0}, {0, 0, 0});
    CHECK(one.blocks == 1);
    CHECK(one.height == HeightLevel::Half);
    CHECK(d.changeBlocks({0, 0, 0}, {0, 0, 0}, {.height = HeightLevel::Full}));
    CHECK(d.at({0, 0, 0}) == Voxel::make(f.stone));
    CHECK(!d.changeBlocks({0, 0, 0}, {0, 0, 0}, {.height = HeightLevel::Full})); // no change, no undo point

    // A region: blocks that refuse the shape are skipped; air and "keep terrain" are left alone.
    size_t skipped = 0;
    CHECK(d.changeBlocks({0, 0, 0}, {2, 1, 2}, {.height = HeightLevel::Quarter}, &skipped));
    CHECK(skipped == 1);
    CHECK(d.at({1, 0, 0}) == Voxel::make(f.stone, VoxelShape::Partial, HeightLevel::Quarter));
    CHECK(d.at({2, 0, 0}) == Voxel::make(f.log));
    CHECK(d.at({0, 1, 0}) == Voxel::air());
    CHECK(d.at({1, 1, 1}) == kStampKeepVoxel);
    const BlockSummary mixed = d.summarize({0, 0, 0}, {2, 1, 2});
    CHECK(mixed.blocks == 3);
    CHECK(!mixed.material);
    CHECK(!mixed.height);

    // Shape and facing, then the block itself; each change is one undo step.
    CHECK(d.changeBlocks({1, 0, 0}, {1, 0, 0}, {.shape = VoxelShape::Ramp, .orient = Orientation::East}));
    CHECK(d.at({1, 0, 0}) == ramp(f.stone, Orientation::East));
    CHECK(d.changeBlocks({1, 0, 0}, {1, 0, 0}, {.material = f.planks}));
    CHECK(d.at({1, 0, 0}) == ramp(f.planks, Orientation::East));
    CHECK(!d.changeBlocks({1, 0, 0}, {1, 0, 0}, {.material = f.log})); // logs can't be ramps
    d.undo();
    CHECK(d.at({1, 0, 0}) == ramp(f.stone, Orientation::East));
    // A full block made partial without a height starts at half.
    d.setVoxel({0, 0, 0}, Voxel::make(f.stone));
    CHECK(d.changeBlocks({0, 0, 0}, {0, 0, 0}, {.shape = VoxelShape::Partial}));
    CHECK(d.at({0, 0, 0}).height() == HeightLevel::Half);
}

TEST_CASE("Stamp decorations and VFX: round-trip, clipboard transforms, and PlacedStamp rotations")
{
    Fixture f;
    StampDocument d(f.w.blocks);
    d.newStamp("tavern_room", {6, 4, 4});
    d.fillBox({0, 0, 0}, {5, 0, 3}, Voxel::make(f.planks));

    StampDecoration dec;
    dec.model = "props/candle_cluster";
    dec.pos = {1.5f, 1.0f, 0.5f};
    dec.yaw = 45.0f;
    dec.scale = 1.25f;
    dec.tint = 0xFFE8C8FFu;
    dec.vfx = "prop.candle_flame";
    dec.vfxSocket = "flame";
    dec.vfxOffset = {0.0f, 0.3f, 0.0f};
    dec.light = StampLight{0xFFB858FFu, 7.0f, 1.2f, {0.0f, 0.35f, 0.0f}};
    REQUIRE(d.addDecoration(dec));

    StampVfx vfx;
    vfx.effect = "world.dust_motes";
    vfx.pos = {3.25f, 2.0f, 2.5f};
    vfx.yaw = 90.0f;
    vfx.tint = 0xFFF0C8FFu;
    vfx.radius = 2.0f;
    REQUIRE(d.addVfx(vfx));
    CHECK(d.validate().empty());

    // JSON save/load round-trip preserves every decoration & VFX field.
    const auto saved = d.save();
    REQUIRE_MESSAGE(saved.error.empty(), saved.error);
    StampDocument loaded(f.w.blocks);
    REQUIRE(loaded.open(saved.json).empty());
    REQUIRE(loaded.state().meta.decorations.size() == 1);
    const auto& ld = loaded.state().meta.decorations[0];
    CHECK(ld.model == dec.model);
    CHECK(ld.pos.x == doctest::Approx(dec.pos.x));
    CHECK(ld.pos.y == doctest::Approx(dec.pos.y));
    CHECK(ld.pos.z == doctest::Approx(dec.pos.z));
    CHECK(ld.yaw == doctest::Approx(dec.yaw));
    CHECK(ld.scale == doctest::Approx(dec.scale));
    CHECK(ld.tint == dec.tint);
    CHECK(ld.vfx == dec.vfx);
    CHECK(ld.vfxSocket == dec.vfxSocket);
    REQUIRE(ld.light.has_value());
    CHECK(ld.light->color == dec.light->color);
    CHECK(ld.light->radius == doctest::Approx(dec.light->radius));
    CHECK(ld.light->intensity == doctest::Approx(dec.light->intensity));

    REQUIRE(loaded.state().meta.vfx.size() == 1);
    const auto& lv = loaded.state().meta.vfx[0];
    CHECK(lv.effect == vfx.effect);
    CHECK(lv.pos.x == doctest::Approx(vfx.pos.x));
    CHECK(lv.yaw == doctest::Approx(vfx.yaw));
    CHECK(lv.radius == doctest::Approx(vfx.radius));

    // Clipboard rotation & mirroring transform positions and yaw cleanly.
    const StampClipboard cb = loaded.copy({0, 0, 0}, {5, 3, 3});
    REQUIRE(cb.decorations.size() == 1);
    REQUIRE(cb.vfx.size() == 1);
    const StampClipboard rot = rotateClipboard(cb, 1); // 6x4x4 -> 4x4x6, (x,z) -> (4-z, x)
    CHECK(rot.decorations[0].pos.x == doctest::Approx(3.5f));
    CHECK(rot.decorations[0].pos.z == doctest::Approx(1.5f));
    CHECK(rot.decorations[0].yaw == doctest::Approx(135.0f));
    CHECK(rot.vfx[0].yaw == doctest::Approx(180.0f));

    const StampClipboard mir = mirrorClipboard(cb, true); // across X: x -> 6-x, yaw -> 360-yaw
    CHECK(mir.decorations[0].pos.x == doctest::Approx(4.5f));
    CHECK(mir.decorations[0].yaw == doctest::Approx(315.0f));

    // PlacedStamp transforms continuous positions & yaw across all 4 rotations.
    CookedStamp cooked;
    cooked.meta = loaded.state().meta;
    cooked.body = loaded.state().body;
    PlacedStamp p;
    p.stamp = &cooked;
    p.minX = 100;
    p.minZ = 200;
    p.groundY = 20;
    p.rotation = 1;
    p.sizeX = 4;
    p.sizeZ = 6;
    const auto wdecs = p.decorations();
    REQUIRE(wdecs.size() == 1);
    CHECK(wdecs[0].pos.x == doctest::Approx(100.0f + 3.5f));
    CHECK(wdecs[0].pos.y == doctest::Approx(20.0f + 1.0f));
    CHECK(wdecs[0].pos.z == doctest::Approx(200.0f + 1.5f));
    CHECK(wdecs[0].yaw == doctest::Approx(135.0f));

    const auto wvfxs = p.vfx();
    REQUIRE(wvfxs.size() == 1);
    CHECK(wvfxs[0].pos.x == doctest::Approx(100.0f + 1.5f));
    CHECK(wvfxs[0].pos.z == doctest::Approx(200.0f + 3.25f));
    CHECK(wvfxs[0].yaw == doctest::Approx(180.0f));
}

TEST_CASE("Stamp decoration hierarchy: parent transforms, reparenting, duplicate subtree, and delete subtree")
{
    Fixture f;
    StampDocument d(f.w.blocks);
    d.newStamp("hier", {8, 4, 8});

    StampDecoration table;
    table.name = "table";
    table.model = "props/table_wood";
    table.pos = {4.0f, 1.0f, 4.0f};
    table.yaw = 90.0f;
    REQUIRE(d.addDecoration(table)); // index 0

    StampDecoration mug;
    mug.name = "mug";
    mug.model = "props/mug";
    mug.parent = 0;
    mug.pos = {0.0f, 0.82f, -0.5f}; // 0.5 m toward table's local -Z -> rotated 90° CW = +X!
    REQUIRE(d.addDecoration(mug)); // index 1

    StampVfx steam;
    steam.effect = "prop.candle_flame";
    steam.parent = 1;
    steam.pos = {0.0f, 0.25f, 0.0f};
    REQUIRE(d.addVfx(steam));

    // Child inherits parent's position and 90° CW rotation: local (0, 0.82, -0.5) -> world (4.5, 1.82, 4.0).
    auto mats = evaluateDecorations(d.state().meta.decorations);
    REQUIRE(mats.size() == 2);
    CHECK(mats[1][3].x == doctest::Approx(4.5f));
    CHECK(mats[1][3].y == doctest::Approx(1.82f));
    CHECK(mats[1][3].z == doctest::Approx(4.0f));
    const glm::mat4 vfxMat = evaluateStampVfx(d.state().meta.vfx[0], mats);
    CHECK(vfxMat[3].x == doctest::Approx(4.5f));
    CHECK(vfxMat[3].y == doctest::Approx(2.07f));
    CHECK(vfxMat[3].z == doctest::Approx(4.0f));

    // Cycle protection: cannot parent table to its own child mug.
    CHECK(!d.reparentDecoration(0, 1));
    CHECK(!d.reparentDecoration(0, 0));

    // Unparenting mug preserves its stamp-local world transform (4.5, 1.82, 4.0, yaw 90°).
    REQUIRE(d.reparentDecoration(1, -1));
    CHECK(d.state().meta.decorations[1].parent == -1);
    CHECK(d.state().meta.decorations[1].pos.x == doctest::Approx(4.5f));
    CHECK(d.state().meta.decorations[1].pos.y == doctest::Approx(1.82f));
    CHECK(d.state().meta.decorations[1].pos.z == doctest::Approx(4.0f));
    CHECK(d.state().meta.decorations[1].yaw == doctest::Approx(90.0f));

    // Reparent back onto table and duplicate the whole table subtree.
    REQUIRE(d.reparentDecoration(1, 0));
    const int dup = d.duplicateDecoration(0);
    CHECK(dup == 2);
    REQUIRE(d.state().meta.decorations.size() == 4);
    CHECK(d.state().meta.decorations[3].parent == 2);
    CHECK(d.state().meta.vfx.size() == 2);
    CHECK(d.state().meta.vfx[1].parent == 3);

    // Deleting the first table removes its child mug & child VFX, and remaps the second table's child to 0!
    REQUIRE(d.removeDecoration(0));
    REQUIRE(d.state().meta.decorations.size() == 2);
    CHECK(d.state().meta.decorations[0].parent == -1);
    CHECK(d.state().meta.decorations[1].parent == 0);
    REQUIRE(d.state().meta.vfx.size() == 1);
    CHECK(d.state().meta.vfx[0].parent == 1);
}

TEST_CASE("Stamp decoration compound collision volumes round-trip through JSON and PlacedStamp")
{
    Fixture f;
    StampDocument d(f.w.blocks);
    d.newStamp("compound_col", {8, 4, 8});

    StampDecoration dec;
    dec.name = "arch_table";
    dec.model = "props/table_wood";
    dec.pos = {4.0f, 1.0f, 4.0f};
    dec.yaw = 90.0f;
    dec.scale = 1.5f;

    DecorationCollider top;
    top.type = CollisionShapeType::Box;
    top.offset = {0.0f, 0.8f, 0.0f};
    top.size = {1.6f, 0.15f, 0.8f};
    top.yaw = 15.0f;

    DecorationCollider leg;
    leg.type = CollisionShapeType::Cylinder;
    leg.offset = {0.0f, 0.4f, 0.0f};
    leg.radius = 0.25f;
    leg.height = 0.8f;

    DecorationCollider orb;
    orb.type = CollisionShapeType::Sphere;
    orb.offset = {0.0f, 1.1f, 0.0f};
    orb.radius = 0.2f;

    DecorationCollider post;
    post.type = CollisionShapeType::Capsule;
    post.offset = {0.6f, 0.5f, 0.0f};
    post.radius = 0.12f;
    post.height = 1.0f;
    post.pitch = 10.0f;

    dec.colliders = {top, leg, orb, post};
    REQUIRE(d.addDecoration(dec));
    CHECK(d.validate().empty());

    const auto saved = d.save();
    REQUIRE(saved.error.empty());

    StampDocument loaded(f.w.blocks);
    REQUIRE(loaded.open(saved.json).empty());
    REQUIRE(loaded.state().meta.decorations.size() == 1);
    const auto lcols = loaded.state().meta.decorations[0].colliders;
    REQUIRE(lcols.size() == 4);
    CHECK(lcols[0].type == CollisionShapeType::Box);
    CHECK(lcols[0].size.x == doctest::Approx(1.6f));
    CHECK(lcols[0].yaw == doctest::Approx(15.0f));
    CHECK(lcols[1].type == CollisionShapeType::Cylinder);
    CHECK(lcols[1].radius == doctest::Approx(0.25f));
    CHECK(lcols[1].height == doctest::Approx(0.8f));
    CHECK(lcols[2].type == CollisionShapeType::Sphere);
    CHECK(lcols[2].radius == doctest::Approx(0.2f));
    CHECK(lcols[3].type == CollisionShapeType::Capsule);
    CHECK(lcols[3].pitch == doctest::Approx(10.0f));

    // Duplicating preserves compound colliders.
    const int dupIdx = loaded.duplicateDecoration(0);
    REQUIRE(dupIdx == 1);
    CHECK(loaded.state().meta.decorations[1].colliders == lcols);

    // PlacedStamp propagates colliders into WorldDecoration.
    CookedStamp cooked;
    cooked.meta = loaded.state().meta;
    cooked.body = loaded.state().body;
    PlacedStamp ps;
    ps.stamp = &cooked;
    ps.minX = 10;
    ps.minZ = 20;
    ps.groundY = 5;
    ps.sizeX = 8;
    ps.sizeZ = 8;
    const auto wdecs = ps.decorations();
    REQUIRE(wdecs.size() == 2);
    CHECK(wdecs[0].colliders.size() == 4);
}

TEST_CASE("StampDocument::replaceMaterial replaces matching blocks and preserves shapes")
{
    Fixture f;
    StampDocument d(f.w.blocks);
    d.newStamp("rep", {3, 2, 1});
    d.setVoxel({0, 0, 0}, Voxel::make(f.stone));
    d.setVoxel({1, 0, 0}, Voxel::make(f.stone, VoxelShape::Partial, HeightLevel::Half));
    d.setVoxel({2, 0, 0}, ramp(f.stone, Orientation::East));
    d.setVoxel({0, 1, 0}, Voxel::make(f.planks));
    d.setVoxel({1, 1, 0}, Voxel::air());
    // {2, 1, 0} stays kStampKeepVoxel.

    size_t replaced = 0, skipped = 0;
    // Replacing stone with log: full stone becomes log, but partial and ramp stone are skipped because log disallows them.
    CHECK(d.replaceMaterial(f.stone, f.log, &replaced, &skipped));
    CHECK(replaced == 1);
    CHECK(skipped == 2);
    CHECK(d.at({0, 0, 0}) == Voxel::make(f.log));
    CHECK(d.at({1, 0, 0}) == Voxel::make(f.stone, VoxelShape::Partial, HeightLevel::Half));
    CHECK(d.at({2, 0, 0}) == ramp(f.stone, Orientation::East));
    CHECK(d.at({0, 1, 0}) == Voxel::make(f.planks));
    CHECK(d.at({1, 1, 0}) == Voxel::air());
    CHECK(d.at({2, 1, 0}) == kStampKeepVoxel);

    // Undo restores the original stone block.
    CHECK(d.undo());
    CHECK(d.at({0, 0, 0}) == Voxel::make(f.stone));

    // Replacing stone with planks replaces all 3 stone cells while preserving their shapes/orientations.
    CHECK(d.replaceMaterial(f.stone, f.planks, &replaced, &skipped));
    CHECK(replaced == 3);
    CHECK(skipped == 0);
    CHECK(d.at({0, 0, 0}) == Voxel::make(f.planks));
    CHECK(d.at({1, 0, 0}) == Voxel::make(f.planks, VoxelShape::Partial, HeightLevel::Half));
    CHECK(d.at({2, 0, 0}) == ramp(f.planks, Orientation::East));
}

TEST_CASE("Stamp zones: round-trip, clipboard transforms, resize, validation, and PlacedStamp rotations")
{
    Fixture f;
    StampDocument d(f.w.blocks);
    d.newStamp("waiting_hall", {10, 5, 8});
    d.fillBox({0, 0, 0}, {9, 0, 7}, Voxel::make(f.stone));
    // Reversed corners get normalized on addZone.
    REQUIRE(d.addZone({StampZoneType::DungeonEntry, {6, 3, 5}, {2, 1, 1}, "crypt"}));
    REQUIRE(d.state().meta.zones.size() == 1);
    CHECK(d.state().meta.zones[0].min == glm::ivec3(2, 1, 1));
    CHECK(d.state().meta.zones[0].max == glm::ivec3(6, 3, 5));
    CHECK(d.validate().empty());

    // Round-trip through JSON save/open.
    const auto saved = d.save();
    REQUIRE_MESSAGE(saved.error.empty(), saved.error);
    StampDocument loaded(f.w.blocks);
    REQUIRE(loaded.open(saved.json).empty());
    CHECK(loaded.state().meta.zones == d.state().meta.zones);

    // Clipboard copy + CW rotation: 10 x 5 x 8 -> 8 x 5 x 10, (x, z) -> (8 - 1 - z, x).
    const StampClipboard cb = loaded.copy({0, 0, 0}, {9, 4, 7});
    REQUIRE(cb.zones.size() == 1);
    const StampClipboard rot = rotateClipboard(cb, 1);
    CHECK(rot.zones[0].min == glm::ivec3(7 - 5, 1, 2));
    CHECK(rot.zones[0].max == glm::ivec3(7 - 1, 3, 6));
    const StampClipboard mir = mirrorClipboard(cb, true); // across X: 9 - x
    CHECK(mir.zones[0].min.x == 9 - 6);
    CHECK(mir.zones[0].max.x == 9 - 2);

    // PlacedStamp transforms zones cleanly across all 4 rotations.
    CookedStamp cooked;
    cooked.meta = loaded.state().meta;
    cooked.body = loaded.state().body;
    for (int r = 0; r < 4; ++r)
    {
        PlacedStamp ps;
        ps.stamp = &cooked;
        ps.minX = 40;
        ps.minZ = -20;
        ps.groundY = 12;
        ps.rotation = r;
        ps.sizeX = r % 2 ? cooked.meta.size.z : cooked.meta.size.x;
        ps.sizeZ = r % 2 ? cooked.meta.size.x : cooked.meta.size.z;
        const auto wz = ps.zones();
        REQUIRE(wz.size() == 1);
        CHECK(wz[0].type == StampZoneType::DungeonEntry);
        CHECK(wz[0].tag == "crypt");
        // Zone volume stays 5 x 3 x 5 = 75 cells in every rotation.
        const glm::ivec3 ext = wz[0].max - wz[0].min + 1;
        CHECK(ext.x * ext.y * ext.z == 75);
        CHECK(wz[0].contains(wz[0].centre()));
        CHECK_FALSE(wz[0].contains(wz[0].centre() + glm::vec3(20.0f, 0.0f, 0.0f)));
    }

    // Validation catches missing tag on dungeon_entry and entrance room without dungeon_exit.
    REQUIRE(d.setZone(0, {StampZoneType::DungeonEntry, {2, 1, 1}, {6, 3, 5}, ""}));
    CHECK_FALSE(d.validate().empty());
    REQUIRE(d.removeZone(0));
    StampMeta rm = d.state().meta;
    rm.type = "dungeon_room";
    rm.room = RoomInfo{"entrance", {{glm::ivec3(5, 1, 7), Orientation::South}}};
    d.setMeta(rm);
    CHECK_FALSE(d.validate().empty());
    REQUIRE(d.addZone({StampZoneType::DungeonExit, {2, 1, 1}, {6, 3, 3}, ""}));
    CHECK(d.validate().empty());

    // Trigger zones require a non-empty tag in both validation and parser.
    REQUIRE(d.addZone({StampZoneType::Trigger, {2, 1, 1}, {6, 3, 3}, "ambush_gate"}));
    CHECK(d.validate().empty());
    const auto trigSaved = d.save();
    REQUIRE_MESSAGE(trigSaved.error.empty(), trigSaved.error);
    StampDocument trigLoaded(f.w.blocks);
    REQUIRE(trigLoaded.open(trigSaved.json).empty());
    CHECK(trigLoaded.state().meta.zones.back().type == StampZoneType::Trigger);
    CHECK(trigLoaded.state().meta.zones.back().tag == "ambush_gate");

    REQUIRE(d.setZone(1, {StampZoneType::Trigger, {2, 1, 1}, {6, 3, 3}, ""}));
    CHECK_FALSE(d.validate().empty());
    const std::string badTriggerJson = R"({"id":"t","type":"custom","size":[4,4,4],"anchor":[0,0,0],"zones":[{"type":"trigger","min":[0,0,0],"max":[1,1,1],"tag":""}]})";
    CHECK_FALSE(parseStampMeta(badTriggerJson).meta.has_value());

    // NoAggro zones require a non-empty tag and round-trip their flags.
    StampZone na{StampZoneType::NoAggro, {1, 1, 1}, {4, 3, 4}, "boss_wait"};
    na.enabled = true;
    na.noAggro = true;
    na.nonAttackable = true;
    na.immobile = true;
    REQUIRE(d.setZone(1, na));
    CHECK(d.validate().empty());
    const auto naSaved = d.save();
    REQUIRE_MESSAGE(naSaved.error.empty(), naSaved.error);
    StampDocument naLoaded(f.w.blocks);
    REQUIRE(naLoaded.open(naSaved.json).empty());
    const StampZone& roundTripped = naLoaded.state().meta.zones.back();
    CHECK(roundTripped.type == StampZoneType::NoAggro);
    CHECK(roundTripped.tag == "boss_wait");
    CHECK(roundTripped.enabled);
    CHECK(roundTripped.noAggro);
    CHECK(roundTripped.nonAttackable);
    CHECK(roundTripped.immobile);

    // Defaults when flags omitted in JSON: enabled=true, no_aggro=true, non_attackable=false, immobile=false.
    const std::string defaultNaJson = R"({"id":"t","type":"custom","size":[4,4,4],"anchor":[0,0,0],"zones":[{"type":"no_aggro","min":[0,0,0],"max":[1,1,1],"tag":"quiet"}]})";
    const auto defaultNa = parseStampMeta(defaultNaJson);
    REQUIRE_MESSAGE(defaultNa.meta.has_value(), defaultNa.error);
    REQUIRE(defaultNa.meta->zones.size() == 1);
    CHECK(defaultNa.meta->zones[0].enabled);
    CHECK(defaultNa.meta->zones[0].noAggro);
    CHECK_FALSE(defaultNa.meta->zones[0].nonAttackable);
    CHECK_FALSE(defaultNa.meta->zones[0].immobile);

    // Missing tag fails both validation and parser.
    REQUIRE(d.setZone(1, {StampZoneType::NoAggro, {1, 1, 1}, {4, 3, 4}, ""}));
    CHECK_FALSE(d.validate().empty());
    const std::string badNaJson = R"({"id":"t","type":"custom","size":[4,4,4],"anchor":[0,0,0],"zones":[{"type":"no_aggro","min":[0,0,0],"max":[1,1,1],"tag":""}]})";
    CHECK_FALSE(parseStampMeta(badNaJson).meta.has_value());
}
