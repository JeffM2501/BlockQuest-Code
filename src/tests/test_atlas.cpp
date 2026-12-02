#include <doctest.h>

#include "bq/render/AtlasPacker.h"
#include "bq/vfs/AssetSystem.h"

#include <cmath>

using namespace bq;

namespace
{

TileImage solid(const std::string& id, u8 r, u8 g, u8 b, i32 size = kTileSize)
{
    TileImage t;
    t.id = id;
    t.width = t.height = size;
    t.rgba.resize(static_cast<size_t>(size * size * 4));
    for (size_t i = 0; i < t.rgba.size(); i += 4)
    {
        t.rgba[i] = r;
        t.rgba[i + 1] = g;
        t.rgba[i + 2] = b;
        t.rgba[i + 3] = 255;
    }
    return t;
}

const u8* pixel(const AtlasLayout& a, i32 x, i32 y) { return &a.mips[0][static_cast<size_t>((y * a.size + x) * 4)]; }

} // namespace

TEST_CASE("Atlas packing is reproducible, sorted and padded")
{
    std::vector<TileImage> tiles = {solid("stone", 100, 100, 100), solid("dirt", 120, 80, 40), solid("grass_top", 60, 160, 40)};
    auto a = packAtlas(tiles, 4096);
    REQUIRE(a);
    // Tile 0 is the missing tile, then ids in sorted order.
    REQUIRE(a->ids.size() == 4);
    CHECK(a->ids[1] == "dirt");
    CHECK(a->ids[2] == "grass_top");
    CHECK(a->ids[3] == "stone");
    CHECK(a->tileOf("stone") == 3);
    CHECK(a->tileOf("nope") == 0);
    CHECK(a->size == 64); // 4 slots of 32 px fit in 64 x 64

    // Same input in another order -> identical pixels.
    std::vector<TileImage> shuffled = {tiles[2], tiles[0], tiles[1]};
    auto b = packAtlas(shuffled, 4096);
    REQUIRE(b);
    CHECK(a->mips[0] == b->mips[0]);

    // Gutters repeat the edge pixels (clamp per tile), so filtering never bleeds into neighbours.
    i32 x, y;
    a->tileOrigin(3, x, y);
    CHECK(pixel(*a, x - 1, y)[0] == 100);
    CHECK(pixel(*a, x - kTileGutter, y - kTileGutter)[0] == 100);
    CHECK(pixel(*a, x + kTileSize + kTileGutter - 1, y + 3)[0] == 100);

    // Mips are capped at log2(tile size) levels.
    CHECK(a->mips.size() == static_cast<size_t>(kAtlasMips));
    CHECK(a->mips.back().size() == static_cast<size_t>((64 >> (kAtlasMips - 1)) * (64 >> (kAtlasMips - 1)) * 4));
    // At the last mip the tile's centre is still the tile's own colour (no bleed).
    const i32 lastSize = 64 >> (kAtlasMips - 1);
    const i32 cx = (x + kTileSize / 2) >> (kAtlasMips - 1), cy = (y + kTileSize / 2) >> (kAtlasMips - 1);
    CHECK(a->mips.back()[static_cast<size_t>((cy * lastSize + cx) * 4)] == 100);
}

TEST_CASE("Wrong-size textures are skipped; the atlas fails loudly when too big")
{
    auto a = packAtlas({solid("ok", 1, 2, 3), solid("tall", 1, 2, 3, 32)}, 4096);
    REQUIRE(a);
    CHECK(a->tileOf("tall") == 0);
    REQUIRE(a->warnings.size() == 1);
    CHECK(a->warnings[0].find("tall") != std::string::npos);

    std::vector<TileImage> many;
    for (int i = 0; i < 100; ++i) many.push_back(solid("t" + std::to_string(i), 0, 0, 0));
    std::string err;
    CHECK_FALSE(packAtlas(many, 256, &err));
    CHECK(err.find("atlas") != std::string::npos);
}

TEST_CASE("Face texture keys resolve from least to most specific")
{
    std::array<std::string, kTextureFaces> f;
    CHECK(resolveFaceTextures({{"all", "a"}, {"sides", "s"}, {"top", "t"}, {"north", "n"}}, f).empty());
    CHECK(f[static_cast<size_t>(TextureFace::Top)] == "t");
    CHECK(f[static_cast<size_t>(TextureFace::Bottom)] == "a");
    CHECK(f[static_cast<size_t>(TextureFace::East)] == "s");
    CHECK(f[static_cast<size_t>(TextureFace::North)] == "n");
    CHECK(f[static_cast<size_t>(TextureFace::Slope)] == "t"); // slope defaults to top
    CHECK(resolveFaceTextures({{"all", "a"}, {"slope", "sl"}}, f).empty());
    CHECK(f[static_cast<size_t>(TextureFace::Slope)] == "sl");
    CHECK_FALSE(resolveFaceTextures({{"diagonal", "x"}}, f).empty());

    auto defs = parseBlockDefs(R"({"blocks":[{"id":1,"name":"grass","textures":{"top":"grass_top","sides":"grass_side","bottom":"dirt"}},
                                            {"id":2,"name":"bad","textures":{"top":5}}]})");
    CHECK_FALSE(defs.ok()); // texture ids must be strings
    REQUIRE(defs.items.size() == 1);
    CHECK(defs.items[0].faceTextures[static_cast<size_t>(TextureFace::South)] == "grass_side");
}

TEST_CASE("Lookup maps (material, face) to tiles; unknown ids use the missing tile")
{
    auto atlas = packAtlas({solid("dirt", 1, 1, 1), solid("grass_top", 2, 2, 2)}, 4096);
    REQUIRE(atlas);
    auto defs = parseBlockDefs(R"({"blocks":[{"id":0,"name":"air"},
        {"id":3,"name":"grass","textures":{"top":"grass_top","all":"dirt"}},
        {"id":4,"name":"plain"},
        {"id":5,"name":"oops","textures":{"all":"not_there"}},
        {"id":6,"name":"fern","render":"cross","solid":false,"textures":{"all":"dirt"}}]})");
    REQUIRE(defs.ok());
    std::vector<std::string> warnings;
    const auto lookup = buildAtlasLookup(defs.items, *atlas, &warnings);
    REQUIRE(lookup.size() == 7u * kTextureFaces);
    auto entry = [&](int mat, TextureFace f)
    { return lookup[static_cast<size_t>(mat * kTextureFaces + static_cast<int>(f))]; };
    i32 x, y;
    atlas->tileOrigin(atlas->tileOf("grass_top"), x, y);
    CHECK(entry(3, TextureFace::Top).u0 == doctest::Approx(static_cast<float>(x) / static_cast<float>(atlas->size)));
    CHECK(entry(3, TextureFace::Top).flags == kLookupTextured);
    CHECK(entry(4, TextureFace::Top).flags == 0.0f); // no textures: debug colour
    CHECK(entry(5, TextureFace::Top).flags == kLookupTextured);
    atlas->tileOrigin(0, x, y);
    CHECK(entry(5, TextureFace::Top).u0 == doctest::Approx(static_cast<float>(x) / static_cast<float>(atlas->size)));
    CHECK(warnings.size() == 1);
    CHECK(entry(6, TextureFace::Cross).flags == kLookupTextured + kLookupCutout);
}

TEST_CASE("Real block textures decode and pack; every shipped mapping resolves")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
    std::string err;
    auto atlas = buildBlockAtlas(assets.vfs, 8192, &err);
    REQUIRE_MESSAGE(atlas, err);
    CHECK(atlas->ids.size() > 100);
    CHECK(atlas->tileOf("grass_top") > 0);
    auto defs = parseBlockDefs(assets.vfs.readText("assets:/data/blocks/core.json").value_or(""));
    REQUIRE(defs.ok());
    std::vector<std::string> warnings;
    buildAtlasLookup(defs.items, *atlas, &warnings);
    CHECK_MESSAGE(warnings.empty(), (warnings.empty() ? "" : warnings[0]));
    // Garbage bytes are rejected cleanly.
    const std::vector<u8> junk = {1, 2, 3, 4, 5};
    CHECK_FALSE(decodePng(junk, "junk", &err));
}
