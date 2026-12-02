#include <doctest.h>

#include "TestWorld.h"

#include "bq/core/JobSystem.h"
#include "bq/persist/RegionFile.h"
#include "bq/sim/ServerWorld.h"
#include "bq/worldgen/WorldGenerator.h"

#include <filesystem>
#include <fstream>

using namespace bq;
using namespace bq::persist;

namespace
{

std::filesystem::path freshDir(const char* name)
{
    const auto dir = std::filesystem::temp_directory_path() / name;
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    return dir;
}

SavedColumn column(i32 x, i32 z, u32 version, u8 fill)
{
    SavedColumn c{{x, z}, version, {}};
    c.chunks.emplace_back(static_cast<u8>(2), std::vector<u8>(100, fill));
    c.chunks.emplace_back(static_cast<u8>(5), std::vector<u8>(7, static_cast<u8>(fill + 1)));
    return c;
}

void loadNow(sim::ServerWorld& w, JobSystem& jobs, ColumnCoord c)
{
    w.require(c, 0.0);
    jobs.waitIdle();
    w.update(0.0);
    REQUIRE(w.loaded(c));
}

} // namespace

TEST_CASE("Region files: encode / decode, negative regions, corruption")
{
    std::vector<SavedColumn> cols{column(-1, -32, 3, 9), column(-32, -1, 1, 40)};
    const auto data = region::encode(-1, -1, cols);
    auto back = region::decode(data, -1, -1);
    REQUIRE(back);
    REQUIRE(back->size() == 2);
    CHECK((*back)[0].coord == ColumnCoord{-1, -32});
    CHECK((*back)[0].version == 3);
    CHECK((*back)[0].chunks == cols[0].chunks);
    CHECK((*back)[1].coord == ColumnCoord{-32, -1});
    CHECK(region::regionOf(-1) == -1);
    CHECK(region::regionOf(-33) == -2);
    CHECK(region::regionOf(31) == 0);

    CHECK_FALSE(region::decode(data, 0, -1)); // a different region's file
    auto truncated = data;
    truncated.resize(data.size() - 3);
    CHECK_FALSE(region::decode(truncated, -1, -1));
    auto junk = data;
    junk[0] = 'X';
    CHECK_FALSE(region::decode(junk, -1, -1));
    auto trailing = data;
    trailing.push_back(0);
    CHECK_FALSE(region::decode(trailing, -1, -1));
}

TEST_CASE("Region files: update merges columns and survives a corrupt file")
{
    const auto dir = freshDir("bq_test_regions");
    REQUIRE(region::update(dir, {column(1, 1, 1, 1), column(40, 2, 1, 2)}));
    CHECK(std::filesystem::exists(region::fileFor(dir, 0, 0)));
    CHECK(std::filesystem::exists(region::fileFor(dir, 1, 0)));
    REQUIRE(region::update(dir, {column(1, 1, 5, 7), column(2, 2, 1, 3)}));
    auto all = region::loadAll(dir);
    REQUIRE(all.size() == 3);
    CHECK(all.at({1, 1}).version == 5); // replaced, not duplicated
    CHECK(all.at({1, 1}).chunks[0].second[0] == 7);

    // A corrupt region is moved aside and rewritten from what we have.
    std::ofstream(region::fileFor(dir, 1, 0), std::ios::binary | std::ios::trunc) << "garbage";
    CHECK(region::loadAll(dir).size() == 2);
    REQUIRE(region::update(dir, {column(41, 3, 1, 4)}));
    CHECK(std::filesystem::exists(std::filesystem::path(region::fileFor(dir, 1, 0)).concat(".corrupt")));
    CHECK(region::loadAll(dir).size() == 3);
}

TEST_CASE("ServerWorld: edited columns are saved and load back over generated terrain")
{
    test::TestWorld content{false};
    WorldGenerator gen{4242, content.data, content.blocks, content.stamps};
    JobSystem jobs{2};
    const auto dir = freshDir("bq_test_world_regions");
    const i32 x = 37, z = -5; // column (1, -1)
    const ColumnCoord cc{1, -1};
    i32 top = 0;
    u32 version = 0;
    {
        sim::ServerWorld w(gen, jobs);
        loadNow(w, jobs, cc);
        top = static_cast<i32>(gen.surfaceHeight(x, z)) + 3;
        CHECK(w.takeDirtyColumns().empty());
        REQUIRE(w.setVoxel(x, top, z, Voxel::make(4)));
        REQUIRE(w.setVoxel(x, top + 40, z, Voxel::make(5))); // another chunk row
        version = w.version(cc);
        auto dirty = w.takeDirtyColumns();
        REQUIRE(dirty.size() == 1);
        CHECK(dirty[0].version == version);
        CHECK(dirty[0].chunks.size() == 2);
        CHECK(w.takeDirtyColumns().empty()); // taken
        CHECK(w.takeDirtyColumns(true).size() == 1); // every edited column
        REQUIRE(region::update(dir, std::move(dirty)));
    }
    sim::ServerWorld w2(gen, jobs);
    w2.setSavedColumns(region::loadAll(dir));
    CHECK(w2.hasSaved(cc));
    loadNow(w2, jobs, cc);
    CHECK_FALSE(w2.hasSaved(cc));
    CHECK(w2.voxelAt(x, top, z).material() == 4);
    CHECK(w2.voxelAt(x, top + 40, z).material() == 5);
    CHECK(w2.version(cc) == version);
    const auto* col = w2.column(cc);
    REQUIRE(col);
    // Hashes cover the saved voxels, so streaming tells clients the column is modified.
    const auto fresh = gen.generateColumn(cc);
    bool differs = false;
    for (size_t i = 0; i < fresh.size(); ++i) differs |= fresh[i].contentHash() != col->hashes[i];
    CHECK(differs);
    w2.update(1000.0, 1.0); // edited columns stay pinned
    CHECK(w2.loaded(cc));
}
