#include <doctest.h>

#include "bq/script/LuaState.h"
#include "bq/vfs/MemoryFileSource.h"
#include "bq/vfs/Vfs.h"

#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#include <sol/sol.hpp>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

using namespace bq;

TEST_CASE("Lua runs scripts and exposes the bq table") {
    script::LuaState lua;
    CHECK_FALSE(lua.runString("x = 6 * 7; bq.log('hello from lua')").has_value());
    CHECK(lua.raw()["x"].get<int>() == 42);
    CHECK(lua.raw()["bq"]["version"].get<std::string>() == "stage0");

    auto err = lua.runString("error('boom')");
    REQUIRE(err);
    CHECK(err->find("boom") != std::string::npos);
    CHECK(lua.runString("this is not lua").has_value());
}

TEST_CASE("Lua sandbox hides io/os/package/dofile") {
    script::LuaState lua;
    CHECK_FALSE(lua.runString("assert(io == nil and os == nil and package == nil and debug == nil)").has_value());
    CHECK_FALSE(lua.runString("assert(dofile == nil and loadfile == nil)").has_value());
    // Bytecode loading is blocked; text chunks still work.
    CHECK_FALSE(lua.runString("assert(load('return 1')() == 1)").has_value());
    CHECK_FALSE(lua.runString("assert(load(string.dump(function() end)) == nil)").has_value());
}

TEST_CASE("Lua loads scripts through the VFS") {
    auto mem = std::make_unique<vfs::MemoryFileSource>();
    mem->addText("scripts/t.lua", "loaded_value = 'yes'");
    vfs::Vfs fs;
    fs.mount("assets", std::move(mem));
    script::LuaState lua;
    CHECK_FALSE(lua.runFile(fs, "assets:/scripts/t.lua").has_value());
    CHECK(lua.raw()["loaded_value"].get<std::string>() == "yes");
    CHECK(lua.runFile(fs, "assets:/scripts/missing.lua").has_value());
}
