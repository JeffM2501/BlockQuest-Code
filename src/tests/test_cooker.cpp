#include <doctest.h>

#include "bq/game/AssetCooker.h"
#include "bq/game/GameContent.h"
#include "bq/vfs/AssetSystem.h"
#include "bq/vfs/PackFileSource.h"
#include "bq/worldgen/StampLibrary.h"

#include <filesystem>

using namespace bq;

TEST_CASE("Cooker: the pack loads the same content, with the same hash, and pre-cooked stamps")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}, nullptr, vfs::AssetMode::Loose));
    std::string err;
    auto loose = loadGameContent(assets.vfs, &err);
    REQUIRE_MESSAGE(loose, err);

    std::vector<u8> pack;
    const CookReport r = cookAssets(assets.paths.assetsRoot, pack);
    REQUIRE_MESSAGE(r.ok, r.error);
    CHECK(r.contentHash == loose->contentHash);
    CHECK(r.files > 100);
    CHECK(r.cookedStamps == loose->stamps.stamps().size());
    CHECK(r.models >= 30); // the starter models and every gear part (Stage 7)
    CHECK(r.clips >= 10);
    CHECK(checkArtFile("models/x.bqmodel", {'B', 'Q', 'M', 'D', 9, 9}).has_value()); // a broken model is refused
    CHECK(checkArtFile("animations/x/y.bqanim", {1, 2, 3}).has_value());
    CHECK_FALSE(checkArtFile("textures/x.png", {1, 2, 3}).has_value()); // not a model or clip
    for (const auto& s : r.skipped) CHECK_MESSAGE(!s.ends_with(".json"), s); // no data left behind

    auto source = vfs::PackFileSource::fromBytes(pack);
    REQUIRE(source);
    CHECK(source->exists("data/game.json"));
    CHECK(source->exists("scripts/bosses/bone_warden.lua"));
    CHECK_FALSE(source->exists("README.md"));
    vfs::Vfs packed;
    packed.mount("assets", std::move(source), 100);
    auto fromPack = loadGameContent(packed, &err);
    REQUIRE_MESSAGE(fromPack, err);
    CHECK(fromPack->contentHash == loose->contentHash);
    REQUIRE(fromPack->stamps.stamps().size() == loose->stamps.stamps().size());
    for (size_t i = 0; i < loose->stamps.stamps().size(); ++i)
    {
        const auto& a = loose->stamps.stamps()[i];
        const CookedStamp* b = fromPack->stamps.find(a.meta.id);
        REQUIRE(b);
        CHECK_MESSAGE(b->body.voxels == a.body.voxels, a.meta.id);
    }

    // A cached body cooked from different JSON is ignored (the layers are cooked instead).
    const auto& s0 = loose->stamps.stamps().front();
    const auto cached = encodeCookedStamp("{\"old\":true}", s0.body);
    StampBody out;
    CHECK_FALSE(stampFromCookedCache(cached, "{\"new\":true}", s0.body.size, out));
    CHECK(stampFromCookedCache(cached, "{\"old\":true}", s0.body.size, out));
    CHECK(out.voxels == s0.body.voxels);
    CHECK_FALSE(stampFromCookedCache(cached, "{\"old\":true}", s0.body.size + glm::ivec3(1), out));

    // Writing the file.
    const auto file = std::filesystem::temp_directory_path() / "bq_test_cook" / "game.bqpak";
    REQUIRE(writePackFile(file, pack));
    CHECK(std::filesystem::file_size(file) == pack.size());
    auto fromFile = vfs::PackFileSource::fromFile(file);
    REQUIRE(fromFile);
    CHECK(fromFile->exists("data/game.json"));
    std::error_code ec;
    std::filesystem::remove_all(file.parent_path(), ec);
}
