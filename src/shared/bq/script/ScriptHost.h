#pragma once
// Sandboxed Lua 5.4 runtime for gameplay scripts (server) and UI hooks (client).
// See docs/SCRIPTING.md.
//
//  - One Lua state; every script file runs in its own environment (its globals are private,
//    the safe standard library is shared read-only through __index).
//  - Sandbox: base (no dofile/loadfile, text-only load), string, table, math, utf8, coroutine.
//    No io, os, package, debug. `bq.require("scripts/lib/x")` loads modules through the VFS only.
//  - Limits: an instruction budget per call (runaway loops raise an error instead of freezing the
//    server) and a memory cap for the whole state. Every call is protected: errors are logged with
//    file:line and never propagate into C++.
//  - Events: scripts register handlers with `bq.events.on("OnItemGathered", fn)`. Unknown event
//    names are rejected (catches typos). Handlers are owned by the script that registered them.
//  - Hooks: a script may `return { modifyStats = function(ctx, stats) ... end, ... }`; C++ calls
//    named hooks on a script by path.
//  - Hot reload: reloading a file removes its handlers and module table, then runs it again.
//    Script-local state is not preserved across reloads.
#include "bq/core/Types.h"

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace sol
{
class state;
}

namespace bq::vfs
{
class Vfs;
class FileWatcher;
} // namespace bq::vfs

namespace bq::script
{

using ScriptValue = std::variant<double, std::string, bool>;
// Event payload / hook context: flat key -> value table. Handlers may modify values.
using ScriptTable = std::map<std::string, ScriptValue>;

struct ScriptLimits
{
    u64 instructionsPerCall = 1'000'000;
    size_t memoryBytes = 64u << 20;
};

struct ScriptStats
{
    u64 calls = 0, errors = 0, reloads = 0, instructionAborts = 0;
    size_t memoryBytes = 0;
    std::string lastError;
};

class ScriptHost
{
public:
    ScriptHost(const vfs::Vfs& vfs, ScriptLimits limits = {});
    ~ScriptHost();
    ScriptHost(const ScriptHost&) = delete;
    ScriptHost& operator=(const ScriptHost&) = delete;

    // Event names scripts may subscribe to (anything else is an error in bq.events.on).
    void setKnownEvents(std::vector<std::string> names) { m_knownEvents = std::move(names); }

    // Run every .lua file under a VFS directory (sorted by path). Returns the number loaded OK.
    size_t loadDirectory(std::string_view virtualDir);
    // (Re)load one script. Returns false (error logged and in stats) on failure.
    bool loadScript(const std::string& virtualPath);
    void unloadScript(const std::string& virtualPath);
    void forgetModules(); // libraries (scripts/lib) are read again when next required
    bool isLoaded(const std::string& virtualPath) const;

    // Dev hot reload: watch the given directory; poll() reloads changed files, returns count.
    // background: scan for changes on a worker thread (game loops), so polling costs nothing.
    void enableHotReload(const std::string& virtualDir, bool background = false);
    size_t pollHotReload();

    // Call every handler of `event` in registration order. Handlers get the payload as a table and
    // may change it; the final values are written back. Returns the number of handlers run.
    size_t dispatch(const std::string& event, ScriptTable& payload);
    size_t handlerCount(const std::string& event) const;

    // Call `hook(ctx, values)` on the module table returned by `scriptPath` if it defines it.
    // `values` (e.g. stats) is passed as a table and read back. Returns false if absent/failed.
    bool callHook(const std::string& scriptPath, const std::string& hook, const ScriptTable& ctx,
        std::map<std::string, double>& values);
    // Like callHook, but collects returned strings (e.g. tooltip lines).
    std::vector<std::string> callHookStrings(const std::string& scriptPath, const std::string& hook, const ScriptTable& ctx);
    bool hasHook(const std::string& scriptPath, const std::string& hook) const;

    // Run a chunk in a fresh environment (tests, console).
    std::optional<std::string> runString(std::string_view source, std::string_view chunkName = "chunk");

    // Bind C++ functions into the `bq` table (done by the game layer, which includes sol2).
    sol::state& lua();
    const ScriptStats& stats() const;
    // Seed for bq.random (the server seeds from the world seed; tests use fixed seeds).
    void setRandomSeed(u64 seed);

    // Used by the allocator / hooks (internal).
    struct Impl;

private:
    std::unique_ptr<Impl> m_impl;
    const vfs::Vfs& m_vfs;
    std::vector<std::string> m_knownEvents;
    std::unique_ptr<vfs::FileWatcher> m_watcher;
};

} // namespace bq::script
