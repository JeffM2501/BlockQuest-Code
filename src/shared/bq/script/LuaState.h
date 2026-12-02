#pragma once
// Sandboxed Lua 5.4 state (via sol2). Stage 0: load/run scripts through the VFS and expose a
// minimal `bq` table. The Gameplay Event Bus and hot reload build on this in Stage 3.
//
// Sandbox: only base (minus dofile/loadfile/load-of-bytecode), string, table, math, utf8 and
// coroutine libraries. No io, os, package, debug. Scripts are loaded only from VFS paths.
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace sol
{
class state;
}

namespace bq::vfs
{
class Vfs;
}

namespace bq::script
{

class LuaState
{
public:
    LuaState();
    ~LuaState();
    LuaState(const LuaState&) = delete;
    LuaState& operator=(const LuaState&) = delete;

    // Run source text. `chunkName` shows in error messages. Returns error text on failure.
    std::optional<std::string> runString(std::string_view source, std::string_view chunkName = "chunk");
    // Load and run a script through the VFS, e.g. "assets:/scripts/hello.lua".
    std::optional<std::string> runFile(const vfs::Vfs& vfs, std::string_view virtualPath);

    sol::state& raw() { return *m_lua; }

private:
    std::unique_ptr<sol::state> m_lua;
};

} // namespace bq::script
