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
        CHECK_MESSAGE(a.blend.foundationBlock == b.blend.foundationBlock, path);
        CHECK_MESSAGE(a.placement.biomes == b.placement.biomes, path);
        CHECK_MESSAGE(a.room.has_value() == b.room.has_value(), path);
        if (a.room && b.room) CHECK_MESSAGE(a.room->doors.size() == b.room->doors.size(), path);
        CHECK_MESSAGE(d.validate().empty(), path);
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
