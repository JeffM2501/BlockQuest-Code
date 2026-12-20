#pragma once
// Small, fixed content set for world-generation tests. It deliberately does not read assets/, so
// golden values don't change when designers edit the real biomes or stamps.
#include "bq/world/BlockRegistry.h"
#include "bq/worldgen/StampLibrary.h"
#include "bq/worldgen/WorldGenData.h"

#include <doctest.h>

#include <string>
#include <unordered_map>

namespace test
{

// Sparse voxel grid for collision/mesher tests.
struct GridSampler : bq::VoxelSampler
{
    std::unordered_map<bq::ChunkCoord, bq::Voxel, bq::ChunkCoordHash> cells;
    bq::Voxel voxelAt(bq::i32 x, bq::i32 y, bq::i32 z) const override
    {
        auto it = cells.find(bq::ChunkCoord{x, y, z});
        return it == cells.end() ? bq::Voxel::air() : it->second;
    }
    void set(bq::i32 x, bq::i32 y, bq::i32 z, bq::Voxel v) { cells[bq::ChunkCoord{x, y, z}] = v; }
};

inline const char* kTestBlocksJson = R"({"blocks":[
  {"id":0,"name":"air","solid":false,"render":"none"},
  {"id":1,"name":"stone"},
  {"id":2,"name":"dirt"},
  {"id":3,"name":"grass"},
  {"id":4,"name":"cobblestone"},
  {"id":5,"name":"planks"},
  {"id":6,"name":"log","allow_partial":false,"allow_ramp":false},
  {"id":7,"name":"leaves","allow_partial":false,"allow_ramp":false},
  {"id":8,"name":"torch","solid":false,"render":"post","light":{"radius":8}},
  {"id":9,"name":"water","render":"liquid"},
  {"id":10,"name":"sand"},
  {"id":11,"name":"gravel"},
  {"id":12,"name":"lava","render":"liquid","flow_range":2,"contact_damage":30,"light":{"radius":12}}
]})";

// 7 x 4 x 5 hut: floor, walls with a doorway, a ramp roof and a torch. Anchor sits on the floor.
inline const char* kTestStampJson = R"({
  "id": "test_hut", "type": "camp", "size": [7, 4, 5], "anchor": [3, 1, 2],
  "blend": { "foundation_depth": 2, "leveling_radius": 3 },
  "placement": { "weight": 1, "max_slope": 6 },
  "markers": [ { "type": "loot_chest", "pos": [1, 1, 1], "tag": "chest" },
               { "type": "mob_spawn",  "pos": [5, 1, 3], "tag": "rat" } ],
  "palette": { ".": "air", "c": "cobblestone", "p": "planks", "t": "torch",
               "n": {"block":"planks","shape":"ramp","orient":"N"},
               "s": {"block":"planks","shape":"ramp","orient":"S"},
               "h": {"block":"planks","shape":"partial","height":2} },
  "layers": [
    [ "ccccccc", "ccccccc", "ccccccc", "ccccccc", "ccccccc" ],
    [ "ppppppp", "p.t...p", "p.....p", "p.....p", "ppp.ppp" ],
    [ "ppppppp", "p.....p", "p.....p", "p.....p", "ppppppp" ],
    [ "sssssss", "sssssss", "hhhhhhh", "nnnnnnn", "nnnnnnn" ]
  ]
})";

struct TestWorld
{
    bq::BlockRegistry blocks;
    bq::WorldGenData data;
    bq::StampLibrary stamps;

    // Water (lakes and streams) is off unless asked for, so older tests see the terrain they expect.
    explicit TestWorld(bool withStamps = true, bool withWater = false)
    {
        auto defs = bq::parseBlockDefs(kTestBlocksJson);
        REQUIRE(defs.ok());
        blocks = bq::BlockRegistry(defs.items);

        data.params.poiDensity = 0.9f;
        bq::BiomeDef plains;
        plains.name = "plains";
        plains.temperature = 0.3f;
        plains.moisture = 0.0f;
        plains.baseHeight = 2.0f;
        plains.rollAmp = 6.0f;
        plains.detailAmp = 1.5f;
        bq::BiomeDef hills = plains;
        hills.name = "hills";
        hills.temperature = -0.3f;
        hills.baseHeight = 10.0f;
        hills.rollAmp = 24.0f;
        hills.detailAmp = 4.0f;
        hills.ridgeAmp = 20.0f;
        data.biomes = {plains, hills};
        data.params.water.enabled = withWater;
        data.params.roads.enabled = false; // no towns here anyway; the test blocks have no road blocks
        std::string err;
        REQUIRE(data.resolve(blocks, &err));

        if (withStamps)
        {
            auto res = bq::loadStamp(kTestStampJson, blocks);
            REQUIRE_MESSAGE(res.stamp, res.error);
            stamps.add(std::move(*res.stamp));
        }
    }
};

} // namespace test
