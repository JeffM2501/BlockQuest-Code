#include "bq/vfs/AssetSystem.h"

#include "bq/core/Log.h"
#include "bq/vfs/LooseFileSource.h"
#include "bq/vfs/PackFileSource.h"

namespace fs = std::filesystem;

namespace bq::vfs
{

const char* nameOf(AssetMode mode) { return mode == AssetMode::Packed ? "packed" : "loose"; }

bool initAssetSystem(AssetSystem& out, const CommandLine& cli,
    std::unique_ptr<MemoryFileSource> embedded, AssetMode mode)
{
    auto resolved = resolveWorkspacePaths(cli);
    if (!resolved.paths)
    {
        BQ_LOG_ERROR("vfs", "{}", resolved.error);
        return false;
    }
    out.paths = *resolved.paths;
    out.mode = mode;
    BQ_LOG_INFO("vfs", "assets root: {} ({})", out.paths.assetsRoot.generic_string(), out.paths.assetsSource);
    BQ_LOG_INFO("vfs", "cache  root: {} ({})", out.paths.cacheRoot.generic_string(), out.paths.cacheSource);
    if (!ensureCacheLayout(out.paths.cacheRoot))
        BQ_LOG_WARN("vfs", "could not create cache layout under {}", out.paths.cacheRoot.generic_string());

    bool mountedPack = false;
    if (mode == AssetMode::Packed)
    {
        std::error_code ec;
        for (const auto& e : fs::directory_iterator(out.paths.cacheRoot / "packs", ec))
        {
            if (e.path().extension() != ".bqpak") continue;
            if (auto pack = PackFileSource::fromFile(e.path()))
            {
                out.vfs.mount("assets", std::move(pack), 100);
                mountedPack = true;
            }
            else
            {
                BQ_LOG_ERROR("vfs", "failed to open pack {}", e.path().generic_string());
            }
        }
        if (!mountedPack)
        {
            // Release runs from cooked packs (scripts\cook.ps1). Loose files only on request.
            if (!cli.has("loose-assets"))
            {
                BQ_LOG_ERROR("vfs", "no .bqpak in {}: run scripts/cook.ps1 (or pass --loose-assets)", (out.paths.cacheRoot / "packs").generic_string());
                return false;
            }
            BQ_LOG_WARN("vfs", "--loose-assets: reading loose files from assets/");
        }
    }
    if (!mountedPack) out.vfs.mount("assets", std::make_unique<LooseFileSource>(out.paths.assetsRoot), 0);

    out.vfs.mount("cache", std::make_unique<LooseFileSource>(out.paths.cacheRoot), 0);
    if (embedded) out.vfs.mount("embedded", std::move(embedded), 0);
    return true;
}

} // namespace bq::vfs
