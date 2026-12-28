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
    std::optional<fs::path> assets, cache, packs;
    std::string master;
    std::string error;
    bool damaged = false;
};

ConfigFile readConfigFile(const fs::path& exeDir, const fs::path& userDir)
{
    ConfigFile out;
    LooseFileSource dir(exeDir);
    auto bytes = dir.read("bq.config.json");
    if (!bytes) return out;
    auto j = nlohmann::json::parse(bytes->begin(), bytes->end(), nullptr, /*allow_exceptions*/ false);
    if (!j.is_object())
    {
        out.error = "bq.config.json beside the program is damaged";
        out.damaged = true;
        return out;
    }
    auto folder = [&](const char* key) -> std::optional<fs::path>
    {
        if (!j.contains(key) || !j[key].is_string()) return std::nullopt;
        std::string s = j[key].get<std::string>();
        constexpr std::string_view user = "{user}";
        if (!s.starts_with(user)) return absoluteFrom(exeDir, toPath(s));
        if (userDir.empty())
        {
            out.error = "could not find your own folder for the game's files (pass --cache <dir>)";
            return std::nullopt;
        }
        s.erase(0, user.size());
        while (!s.empty() && (s.front() == '/' || s.front() == '\\')) s.erase(0, 1);
        return absoluteFrom(userDir, toPath(s));
    };
    out.assets = folder("assets");
    out.cache = folder("cache");
    out.packs = folder("packs");
    if (j.contains("master") && j["master"].is_string()) out.master = j["master"].get<std::string>();
    return out;
}

} // namespace

PathResolveResult resolveWorkspacePaths(const PathResolveInput& in)
{
    PathResolveResult result;
    WorkspacePaths p;
    const ConfigFile cfg = readConfigFile(in.exeDir, in.userDir);
    if (cfg.damaged) // not a reason to use some other folder that happens to be near
    {
        result.error = cfg.error;
        return result;
    }
    p.packaged = cfg.packs.has_value();
    p.masterUrl = cfg.master;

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
    else if (!p.packaged && defaultRoot())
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
    else if (!p.packaged && defaultRoot())
    {
        p.cacheRoot = *defaultRoot() / "cache";
        p.cacheSource = "default";
    }

    std::error_code ec;
    if (p.assetsRoot.empty() && !p.packaged)
    {
        result.error = !cfg.error.empty() ? cfg.error : "could not locate assets/ (pass --assets <dir> or set BQ_ASSETS_DIR)";
        return result;
    }
    if (!p.assetsRoot.empty() && !fs::is_directory(p.assetsRoot, ec))
    {
        result.error = "assets directory does not exist: " + p.assetsRoot.string();
        return result;
    }
    if (p.cacheRoot.empty())
    {
        result.error = !cfg.error.empty() ? cfg.error : "could not locate cache/ (pass --cache <dir> or set BQ_CACHE_DIR)";
        return result;
    }
    p.packsDir = cfg.packs ? *cfg.packs : p.cacheRoot / "packs";
    result.paths = std::move(p);
    return result;
}

PathResolveResult resolveWorkspacePaths(const CommandLine& cli)
{
    PathResolveInput in;
    in.cli = cli;
    in.exeDir = platform::executableDir();
    in.workingDir = fs::current_path();
    in.userDir = platform::userDataDir();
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
