#include "bq/script/LuaState.h"

#include "bq/core/Log.h"
#include "bq/vfs/Vfs.h"

#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#include <sol/sol.hpp>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

namespace bq::script
{

LuaState::LuaState() : m_lua(std::make_unique<sol::state>())
{
    sol::state& lua = *m_lua;
    lua.open_libraries(sol::lib::base, sol::lib::string, sol::lib::table, sol::lib::math,
        sol::lib::utf8, sol::lib::coroutine);
    // Remove filesystem / bytecode entry points from the base library.
    lua["dofile"] = sol::nil;
    lua["loadfile"] = sol::nil;
    // `load` stays available for text chunks only: precompiled bytecode can break the VM's safety.
    lua.safe_script(R"(
        local rawload = load
        load = function(chunk, name, _mode, env) return rawload(chunk, name, "t", env) end
    )",
        "@bq_sandbox");

    sol::table bqTable = lua.create_named_table("bq");
    bqTable.set_function("log", [](const std::string& msg)
    {
        BQ_LOG_INFO("lua", "{}", msg);
    });
    bqTable["version"] = "stage0";
}

LuaState::~LuaState() = default;

std::optional<std::string> LuaState::runString(std::string_view source, std::string_view chunkName)
{
    sol::load_result chunk = m_lua->load(source, std::string(chunkName), sol::load_mode::text);
    if (!chunk.valid())
    {
        sol::error err = chunk;
        return std::string(err.what());
    }
    sol::protected_function fn = chunk;
    sol::protected_function_result result = fn();
    if (!result.valid())
    {
        sol::error err = result;
        return std::string(err.what());
    }
    return std::nullopt;
}

std::optional<std::string> LuaState::runFile(const vfs::Vfs& vfs, std::string_view virtualPath)
{
    auto text = vfs.readText(virtualPath);
    if (!text) return "script not found: " + std::string(virtualPath);
    return runString(*text, "@" + std::string(virtualPath));
}

} // namespace bq::script
