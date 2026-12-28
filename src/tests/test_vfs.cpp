#include <doctest.h>

#include "bq/core/Platform.h"
#include "bq/persist/Database.h"
#include "bq/vfs/FileWatcher.h"
#include "bq/vfs/LooseFileSource.h"
#include "bq/vfs/MemoryFileSource.h"
#include "bq/vfs/PackFileSource.h"
#include "bq/vfs/PathConfig.h"
#include "bq/vfs/Vfs.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>

using namespace bq;
using namespace bq::vfs;
namespace fs = std::filesystem;

namespace
{
// Temporary directory removed at scope exit.
struct TempDir
{
    fs::path path;
    TempDir()
    {
        path = fs::temp_directory_path() /
            ("bq_test_" + std::to_string(std::hash<std::string>{}(std::to_string(reinterpret_cast<uintptr_t>(this)))));
        fs::remove_all(path);
        fs::create_directories(path);
    }
    ~TempDir()
    {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    void write(const std::string& rel, const std::string& text) const
    {
        fs::create_directories((path / rel).parent_path());
        std::ofstream(path / rel, std::ios::binary) << text;
    }
};
} // namespace

TEST_CASE("normalizeRelative cleans paths and rejects escapes")
{
    CHECK(normalizeRelative("data/game.json") == "data/game.json");
    CHECK(normalizeRelative("data\\blocks\\core.json") == "data/blocks/core.json");
    CHECK(normalizeRelative("./data//x.json") == "data/x.json");
    CHECK(normalizeRelative("") == "");
    CHECK_FALSE(normalizeRelative("../secret").has_value());
    CHECK_FALSE(normalizeRelative("data/../../x").has_value());
    CHECK_FALSE(normalizeRelative("/etc/passwd").has_value());
    CHECK_FALSE(normalizeRelative("C:/Windows").has_value());
}

TEST_CASE("parseVirtualPath splits mount and path")
{
    auto vp = parseVirtualPath("assets:/data/game.json");
    REQUIRE(vp);
    CHECK(vp->mount == "assets");
    CHECK(vp->path == "data/game.json");
    CHECK_FALSE(parseVirtualPath("no-mount").has_value());
    CHECK_FALSE(parseVirtualPath("assets:/../x").has_value());
    CHECK_FALSE(parseVirtualPath("Assets:/x").has_value()); // mounts are lowercase
}

TEST_CASE("Vfs reads loose files and higher-priority sources shadow lower ones")
{
    TempDir dir;
    dir.write("data/game.json", "loose");
    dir.write("data/only_loose.txt", "x");

    Vfs vfs;
    vfs.mount("assets", std::make_unique<LooseFileSource>(dir.path), 0);
    CHECK(vfs.readText("assets:/data/game.json") == "loose");
    CHECK_FALSE(vfs.readText("assets:/missing.txt").has_value());
    CHECK_FALSE(vfs.read("assets:/../outside").has_value());

    std::map<std::string, Bytes> files;
    files["data/game.json"] = Bytes{'p', 'a', 'c', 'k'};
    auto pack = PackFileSource::fromBytes(buildPack(files));
    REQUIRE(pack);
    vfs.mount("assets", std::move(pack), 100);
    CHECK(vfs.readText("assets:/data/game.json") == "pack");
    CHECK(vfs.readText("assets:/data/only_loose.txt") == "x");

    auto all = vfs.list("assets:/data");
    CHECK(all == std::vector<std::string>{"assets:/data/game.json", "assets:/data/only_loose.txt"});
}

TEST_CASE("Pack format rejects corrupt images")
{
    std::map<std::string, Bytes> files{{"a.txt", Bytes{1, 2, 3}}};
    Bytes img = buildPack(files);
    CHECK(PackFileSource::fromBytes(img) != nullptr);

    Bytes badMagic = img;
    badMagic[0] = 'X';
    CHECK(PackFileSource::fromBytes(badMagic) == nullptr);

    Bytes truncated(img.begin(), img.end() - 2); // entry claims 3 bytes, only 1 left
    CHECK(PackFileSource::fromBytes(truncated) == nullptr);
}

TEST_CASE("MemoryFileSource list is filtered by directory")
{
    auto mem = std::make_unique<MemoryFileSource>();
    mem->addText("shaders/a.dxil", "a");
    mem->addText("shaders/sub/b.dxil", "b");
    mem->addText("fonts/f.ttf", "f");
    Vfs vfs;
    vfs.mount("embedded", std::move(mem));
    CHECK(vfs.list("embedded:/shaders", false) == std::vector<std::string>{"embedded:/shaders/a.dxil"});
    CHECK(vfs.list("embedded:/shaders", true).size() == 2);
}

TEST_CASE("A packaged program finds its files beside itself and the player's in their own folder")
{
    // Inside a workspace on purpose: a package must never read the workspace's files.
    TempDir ws;
    ws.write("code/premake5.lua", "");
    ws.write("assets/data/game.json", "{}");
    const fs::path name = fs::path(u8"Spiel \u00e9\u00df \u5192\u967a"); // a space, accents, and letters no Western code page has
    const fs::path game = ws.path / "releases" / name;
    fs::create_directories(game);
    auto config = [&](const std::string& text)
    { std::ofstream(game / "bq.config.json", std::ios::binary) << text; };
    config(R"({"packs": ".", "cache": "{user}/BlockQuest", "master": "https://master.example"})");

    PathResolveInput in;
    in.exeDir = game;
    in.workingDir = ws.path / "code";
    in.userDir = ws.path / "home" / name;
    const auto r = resolveWorkspacePaths(in);
    REQUIRE(r.paths);
    CHECK(r.paths->packaged);
    CHECK(r.paths->assetsRoot.empty());
    CHECK(fs::equivalent(r.paths->packsDir, game));
    CHECK(r.paths->cacheRoot.parent_path().filename() == name);
    CHECK(r.paths->cacheRoot.filename() == "BlockQuest");
    CHECK(r.paths->masterUrl == "https://master.example");
    CHECK_FALSE(fs::exists(r.paths->cacheRoot)); // looking makes nothing

    // --cache moves the player's files, not the game's.
    in.cli = CommandLine(std::vector<std::string>{"game", "--cache", "elsewhere"});
    const auto moved = resolveWorkspacePaths(in);
    REQUIRE(moved.paths);
    CHECK(moved.paths->cacheRoot.filename() == "elsewhere");
    CHECK(fs::equivalent(moved.paths->packsDir, game));

    in.cli = {};
    in.userDir.clear();
    CHECK_FALSE(resolveWorkspacePaths(in).paths);
    CHECK(resolveWorkspacePaths(in).error.find("--cache") != std::string::npos);

    // A damaged file is named, though there is a workspace to fall back on.
    in.userDir = ws.path;
    config("{ \"packs\": ");
    const auto damaged = resolveWorkspacePaths(in);
    CHECK_FALSE(damaged.paths);
    CHECK(damaged.error.find("damaged") != std::string::npos);

    CHECK_FALSE(platform::userDataDir().empty());
}

TEST_CASE("Folder names in any language survive as text and hold a database")
{
    // src/windows.manifest: without it, Windows turns names into its own code page, and those it
    // has no letters for can't be opened or even printed.
    TempDir dir;
    const fs::path p = dir.path / fs::path(u8"\u00e9\u00df \u5192\u967a \u0416");
    fs::create_directories(p);
    CHECK(fs::path(p.string()) == p);
    CHECK(fs::is_directory(p.generic_string()));
    persist::Database db;
    CHECK(db.open(p / "game.db"));
    db.close();
    CHECK(fs::exists(p / "game.db"));
}

TEST_CASE("Workspace path resolution precedence: cli > env > default")
{
    TempDir ws;
    ws.write("code/premake5.lua", "");
    ws.write("assets/data/game.json", "{}");
    ws.write("cache/README.txt", "");
    ws.write("alt_assets/x", "");
    const fs::path exeDir = ws.path / "cache/build/bin/Debug-x64/Server";
    fs::create_directories(exeDir);

    PathResolveInput in;
    in.exeDir = exeDir;
    in.workingDir = ws.path / "code";

    auto def = resolveWorkspacePaths(in);
    REQUIRE(def.paths);
    CHECK(fs::equivalent(def.paths->assetsRoot, ws.path / "assets"));
    CHECK(def.paths->assetsSource == "default");
    CHECK(def.paths->cacheRoot.filename() == "cache");

    in.envAssets = (ws.path / "alt_assets").string();
    auto env = resolveWorkspacePaths(in);
    REQUIRE(env.paths);
    CHECK(env.paths->assetsSource == "env");
    CHECK(fs::equivalent(env.paths->assetsRoot, ws.path / "alt_assets"));

    in.cli = CommandLine(std::vector<std::string>{"x", "--assets", "../assets"});
    auto cli = resolveWorkspacePaths(in);
    REQUIRE(cli.paths);
    CHECK(cli.paths->assetsSource == "cli");
    CHECK(fs::equivalent(cli.paths->assetsRoot, ws.path / "assets"));

    in.cli = CommandLine(std::vector<std::string>{"x", "--assets", "does/not/exist"});
    CHECK_FALSE(resolveWorkspacePaths(in).paths.has_value());
}

TEST_CASE("FileWatcher reports changed loose files")
{
    TempDir dir;
    dir.write("scripts/a.lua", "v1");
    Vfs vfs;
    vfs.mount("assets", std::make_unique<LooseFileSource>(dir.path));
    FileWatcher watcher(vfs);
    watcher.watch("assets:/scripts/a.lua");
    CHECK(watcher.poll().empty());
    fs::last_write_time(dir.path / "scripts/a.lua",
        fs::last_write_time(dir.path / "scripts/a.lua") + std::chrono::seconds(5));
    CHECK(watcher.poll() == std::vector<std::string>{"assets:/scripts/a.lua"});
    CHECK(watcher.poll().empty());
}

TEST_CASE("FileWatcher in the background finds changes off the caller's thread")
{
    TempDir dir;
    dir.write("ui/a.json", "{}");
    Vfs vfs;
    vfs.mount("assets", std::make_unique<LooseFileSource>(dir.path));
    FileWatcher watcher(vfs);
    watcher.watchDirectory("assets:/ui", ".json");
    watcher.startBackground(0.05);
    CHECK(watcher.background());
    CHECK(watcher.poll().empty());
    fs::last_write_time(dir.path / "ui/a.json", fs::last_write_time(dir.path / "ui/a.json") + std::chrono::seconds(5));
    dir.write("ui/b.json", "{}");
    std::vector<std::string> got;
    for (int i = 0; i < 100 && got.size() < 2; ++i)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        for (auto& p : watcher.poll()) got.push_back(p);
    }
    std::sort(got.begin(), got.end());
    CHECK(got == std::vector<std::string>{"assets:/ui/a.json", "assets:/ui/b.json"});
    CHECK(watcher.poll().empty());
}
