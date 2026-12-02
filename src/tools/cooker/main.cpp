// BlockQuest asset cooker (Stage 6A, docs/VFS_AND_ASSETS.md): packs assets/ into
// cache/packs/game.bqpak for Release builds, validating the content on the way.
//
//   Cooker [--assets DIR] [--cache DIR] [--out FILE]
//
// scripts\build.ps1 -Config Release runs it after the build; scripts\cook.ps1 runs it alone.
#include "bq/core/Clock.h"
#include "bq/core/CommandLine.h"
#include "bq/core/Log.h"
#include "bq/game/AssetCooker.h"
#include "bq/vfs/AssetSystem.h"

#include <cstdio>

using namespace bq;

int main(int argc, char** argv) {
    CommandLine cli(argc, argv);
    vfs::AssetSystem assets;
    if (!vfs::initAssetSystem(assets, cli, nullptr, vfs::AssetMode::Loose)) return 1;
    const auto t0 = Clock::now();
    std::vector<u8> pack;
    const CookReport r = cookAssets(assets.paths.assetsRoot, pack);
    if (!r.ok) {
        BQ_LOG_ERROR("cooker", "cook failed: {}", r.error);
        return 1;
    }
    const auto out = cli.has("out") ? std::filesystem::path(cli.getOr("out", "")) : assets.paths.cacheRoot / "packs" / "game.bqpak";
    if (!writePackFile(out, pack)) {
        BQ_LOG_ERROR("cooker", "could not write {}", out.generic_string());
        return 1;
    }
    BQ_LOG_INFO("cooker", "{}: {} files + {} cooked stamps, {:.1f} MB, content hash {:016x} ({:.0f} ms)", out.generic_string(), r.files,
                r.cookedStamps, static_cast<double>(r.packBytes) / (1024.0 * 1024.0), r.contentHash, secondsSince(t0) * 1000.0);
    for (const auto& s : r.skipped) BQ_LOG_DEBUG("cooker", "  skipped {}", s);
    return 0;
}
