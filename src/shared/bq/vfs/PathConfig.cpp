#include "bq/vfs/PathConfig.h"

#include "bq/core/Platform.h"
#include "bq/vfs/LooseFileSource.h"

#include <nlohmann/json.hpp>

namespace fs = std::filesystem;

namespace bq::vfs
{
namespace
{

fs::path toPath(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }

fs::path absoluteFrom(const fs::path& base, const fs::path& p)
{
    std::error_code ec;
    fs::path full = p.is_absolute() ? p : base / p;
    auto canon = fs::weakly_canonical(full, ec);
    return ec ? full.lexically_normal() : canon;
}

std::optional<fs::path> findWorkspaceRoot(const fs::path& start)
{
    std::error_code ec;
    for (fs::path dir = start; !dir.empty(); dir = dir.parent_path())
    {
        if (fs::is_directory(dir / "code", ec) && fs::is_directory(dir / "assets", ec)) return dir;
        if (dir == dir.parent_path()) break;
    }
    return std::nullopt;
}

struct ConfigFile
{
    std::optional<fs::path> assets, cache;
};

ConfigFile readConfigFile(const fs::path& exeDir)
{
    ConfigFile out;
    LooseFileSource dir(exeDir);
    auto bytes = dir.read("bq.config.json");
    if (!bytes) return out;
    auto j = nlohmann::json::parse(bytes->begin(), bytes->end(), nullptr, /*allow_exceptions*/ false);
    if (!j.is_object()) return out;
    if (j.contains("assets") && j["assets"].is_string())
        out.assets = absoluteFrom(exeDir, toPath(j["assets"].get<std::string>()));
    if (j.contains("cache") && j["cache"].is_string())
        out.cache = absoluteFrom(exeDir, toPath(j["cache"].get<std::string>()));
    return out;
}

} // namespace

PathResolveResult resolveWorkspacePaths(const PathResolveInput& in)
{
    PathResolveResult result;
    WorkspacePaths p;
    const ConfigFile cfg = readConfigFile(in.exeDir);

    std::optional<fs::path> root;
    auto defaultRoot = [&]() -> const std::optional<fs::path>&
    {
        if (!root)
        {
            root = findWorkspaceRoot(in.exeDir);
            if (!root) root = findWorkspaceRoot(in.workingDir);
        }
        return root;
    };

    if (auto v = in.cli.get("assets"); v && !v->empty())
    {
        p.assetsRoot = absoluteFrom(in.workingDir, toPath(*v));
        p.assetsSource = "cli";
    }
    else if (in.envAssets)
    {
        p.assetsRoot = absoluteFrom(in.workingDir, toPath(*in.envAssets));
        p.assetsSource = "env";
    }
    else if (cfg.assets)
    {
        p.assetsRoot = *cfg.assets;
        p.assetsSource = "config";
    }
    else if (defaultRoot())
    {
        p.assetsRoot = *defaultRoot() / "assets";
        p.assetsSource = "default";
    }

    if (auto v = in.cli.get("cache"); v && !v->empty())
    {
        p.cacheRoot = absoluteFrom(in.workingDir, toPath(*v));
        p.cacheSource = "cli";
    }
    else if (in.envCache)
    {
        p.cacheRoot = absoluteFrom(in.workingDir, toPath(*in.envCache));
        p.cacheSource = "env";
    }
    else if (cfg.cache)
    {
        p.cacheRoot = *cfg.cache;
        p.cacheSource = "config";
    }
    else if (defaultRoot())
    {
        p.cacheRoot = *defaultRoot() / "cache";
        p.cacheSource = "default";
    }

    std::error_code ec;
    if (p.assetsRoot.empty())
    {
        result.error = "could not locate assets/ (pass --assets <dir> or set BQ_ASSETS_DIR)";
        return result;
    }
    if (!fs::is_directory(p.assetsRoot, ec))
    {
        result.error = "assets directory does not exist: " + p.assetsRoot.string();
        return result;
    }
    if (p.cacheRoot.empty())
    {
        result.error = "could not locate cache/ (pass --cache <dir> or set BQ_CACHE_DIR)";
        return result;
    }
    result.paths = std::move(p);
    return result;
}

PathResolveResult resolveWorkspacePaths(const CommandLine& cli)
{
    PathResolveInput in;
    in.cli = cli;
    in.exeDir = platform::executableDir();
    in.workingDir = fs::current_path();
    in.envAssets = platform::getEnv("BQ_ASSETS_DIR");
    in.envCache = platform::getEnv("BQ_CACHE_DIR");
    return resolveWorkspacePaths(in);
}

bool ensureCacheLayout(const fs::path& cacheRoot)
{
    std::error_code ec;
    bool ok = true;
    for (const char* sub : {"build", "shaders", "packs", "logs", "tools"})
    {
        fs::create_directories(cacheRoot / sub, ec);
        ok = ok && !ec;
    }
    return ok;
}

} // namespace bq::vfs
