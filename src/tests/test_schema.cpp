#include <doctest.h>

#include "bq/schema/Chunk.h"
#include "bq/schema/Definitions.h"
#include "bq/schema/Entity.h"
#include "bq/schema/Stamp.h"

using namespace bq;

TEST_CASE("Voxel bitfield packs and unpacks every field")
{
    for (MaterialId m : {MaterialId{0}, MaterialId{1}, MaterialId{77}, kMaxMaterial})
    {
        for (int s = 0; s <= 5; ++s)
        {
            for (int h = 0; h <= 3; ++h)
            {
                for (int o = 0; o <= 3; ++o)
                {
                    const Voxel v = Voxel::make(m, static_cast<VoxelShape>(s), static_cast<HeightLevel>(h),
                        static_cast<Orientation>(o));
                    CHECK(v.material() == m);
                    CHECK(v.shape() == static_cast<VoxelShape>(s));
                    CHECK(v.height() == static_cast<HeightLevel>(h));
                    CHECK(v.orientation() == static_cast<Orientation>(o));
                    CHECK((v.bits >> kUsedBits) == 0u); // reserved bits untouched
                }
            }
        }
    }
    CHECK(Voxel::air().isEmpty());
    CHECK(Voxel::make(5, VoxelShape::Partial, HeightLevel::Half).topHeight() == doctest::Approx(0.5f));
    CHECK(Voxel::make(5, VoxelShape::Partial, HeightLevel::Quarter).topHeight() == doctest::Approx(0.25f));
    CHECK(Voxel::make(5).topHeight() == doctest::Approx(1.0f));
}

TEST_CASE("Chunk serialization round-trips (raw and RLE)")
{
    Chunk c({3, -1, 7});
    c.fill(Voxel::make(1));
    for (int x = 0; x < kChunkSize; ++x) c.set(x, 31, x % 7, Voxel::air());
    c.set(5, 10, 5, Voxel::make(9, VoxelShape::Ramp, HeightLevel::Full, Orientation::West));
    c.set(6, 10, 5, Voxel::make(9, VoxelShape::Partial, HeightLevel::ThreeQuarter));

    for (auto comp : {ChunkCompression::Raw, ChunkCompression::Rle})
    {
        auto bytes = c.serialize(comp);
        auto back = Chunk::deserialize(bytes);
        REQUIRE(back);
        CHECK(back->coord() == c.coord());
        CHECK(back->toVector() == c.toVector());
    }
    CHECK(c.serialize(ChunkCompression::Rle).size() < c.serialize(ChunkCompression::Raw).size());

    auto bytes = c.serialize();
    bytes.resize(bytes.size() - 3);
    CHECK_FALSE(Chunk::deserialize(bytes).has_value());
}

TEST_CASE("Chunk storage stays compact and correct across modes")
{
    Chunk c({0, 0, 0});
    CHECK(c.isEmpty());
    CHECK(c.memoryBytes() < 256);
    c.set(1, 2, 3, Voxel::make(4));
    CHECK_FALSE(c.isUniform());
    CHECK(c.get(1, 2, 3) == Voxel::make(4));
    CHECK(c.get(0, 0, 0) == Voxel::air());
    CHECK(c.memoryBytes() < 40 * 1024);
    // Force the raw fallback with more than 256 distinct values.
    for (int i = 0; i < 300; ++i) c.set(i % 32, (i / 32) % 32, 5, Voxel::make(static_cast<MaterialId>(i + 1)));
    for (int i = 0; i < 300; ++i) CHECK(c.get(i % 32, (i / 32) % 32, 5).material() == i + 1);
    CHECK(c.get(1, 2, 3) == Voxel::make(4));
    const auto copy = Chunk::fromVoxels({0, 0, 0}, c.toVector());
    CHECK(copy.toVector() == c.toVector());
    c.fill(Voxel::make(1));
    CHECK(c.isUniform());
    CHECK(Chunk::fromVoxels({}, Chunk({}, Voxel::make(2)).toVector()).isUniform());
}

TEST_CASE("Chunk index order is x + z*32 + y*1024")
{
    CHECK(Chunk::index(1, 0, 0) == 1);
    CHECK(Chunk::index(0, 0, 1) == 32);
    CHECK(Chunk::index(0, 1, 0) == 1024);
    CHECK(Chunk::index(31, 31, 31) == kChunkVolume - 1);
}

TEST_CASE("Stamp metadata parses and validates")
{
    auto ok = parseStampMeta(R"({
        "id": "camp_small", "type": "camp", "size": [9, 6, 9], "anchor": [4, 1, 4],
        "blend": { "foundation_depth": 3, "leveling_radius": 2 },
        "markers": [ { "type": "loot_chest", "pos": [4, 1, 2], "tag": "loot_camp_t1" },
                     { "type": "mob_spawn",  "pos": [1, 1, 1], "tag": "bandit" } ]
    })");
    REQUIRE(ok.meta);
    CHECK(ok.meta->size == glm::ivec3(9, 6, 9));
    CHECK(ok.meta->blend.foundationDepth == 3);
    CHECK(ok.meta->markers.size() == 2);
    CHECK(ok.meta->markers[0].type == StampMarkerType::LootChest);

    CHECK_FALSE(parseStampMeta(R"({"id":"x","size":[0,1,1],"anchor":[0,0,0]})").meta);
    CHECK_FALSE(parseStampMeta(R"({"id":"x","size":[1,1,1],"anchor":[0,0,0],"markers":[{"type":"nope","pos":[0,0,0]}]})").meta);
    CHECK_FALSE(parseStampMeta("not json").meta);
}

TEST_CASE("Stamp body round-trips")
{
    StampBody b;
    b.size = {2, 3, 4};
    b.voxels.resize(24, Voxel::make(2));
    b.voxels[5] = Voxel::make(3, VoxelShape::OuterCorner, HeightLevel::Full, Orientation::South);
    auto back = StampBody::deserialize(b.serialize());
    REQUIRE(back);
    CHECK(back->size == b.size);
    CHECK(back->voxels == b.voxels);
}

TEST_CASE("Block and item definitions parse with validation")
{
    auto blocks = parseBlockDefs(R"({"blocks":[{"id":0,"name":"air","solid":false},{"id":1,"name":"stone"}]})");
    CHECK(blocks.ok());
    CHECK(blocks.items.size() == 2);
    CHECK_FALSE(blocks.items[0].solid);

    auto dup = parseBlockDefs(R"({"blocks":[{"id":1,"name":"a"},{"id":1,"name":"b"}]})");
    CHECK_FALSE(dup.ok());
    auto tooBig = parseBlockDefs(R"({"blocks":[{"id":5000,"name":"a"}]})");
    CHECK_FALSE(tooBig.ok());

    CHECK(equipSlotFromString("ring") == EquipSlot::Ring);
    CHECK_FALSE(equipSlotFromString("tail"));

    auto fxBlocks = parseBlockDefs(R"({"blocks":[
        {"id":0,"name":"air","solid":false},
        {"id":1,"name":"campfire","render":"model","model":"campfire_simiple","particles":{"effect":"block.campfire","offset":[0.0,0.25,0.0]}},
        {"id":2,"name":"torch","particles":"block.torch"}
    ]})");
    REQUIRE(fxBlocks.ok());
    REQUIRE(fxBlocks.items[1].particles);
    CHECK(fxBlocks.items[1].particles->effect == "block.campfire");
    CHECK(fxBlocks.items[1].particles->offset[1] == doctest::Approx(0.25f));
    REQUIRE(fxBlocks.items[2].particles);
    CHECK(fxBlocks.items[2].particles->effect == "block.torch");
    CHECK(fxBlocks.items[2].particles->offset[1] == doctest::Approx(0.5f));

    CHECK_FALSE(parseBlockDefs(R"({"blocks":[{"id":1,"name":"bad","particles":{"effect":""}}]})").ok());
    CHECK_FALSE(parseBlockDefs(R"({"blocks":[{"id":1,"name":"bad","particles":{"effect":"x","offset":[1,2]}}]})").ok());
}

TEST_CASE("EnTT registry works with core components")
{
    Registry reg;
    auto e = reg.create();
    reg.emplace<Transform>(e).position = {1, 2, 3};
    reg.emplace<PlayerTag>(e, 7u);
    CHECK(reg.get<PlayerTag>(e).clientId == 7u);
    CHECK(reg.view<Transform, PlayerTag>().size_hint() == 1);
}
