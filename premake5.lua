-- BlockQuest workspace definition.
-- Generate with scripts/generate.ps1 (Windows, vs2026) or scripts/generate.sh (Linux, gmake).
-- All generated project files and build output land in ../cache/build so code/ stays clean.

include "premake/options.lua"
include "premake/helpers.lua"

BQ = {}
BQ.CodeDir  = path.getabsolute(_SCRIPT_DIR)
BQ.CacheDir = path.getabsolute(_OPTIONS["cache-dir"] or path.join(BQ.CodeDir, "../cache"))
BQ.BuildDir = path.join(BQ.CacheDir, "build")
BQ.ExtDir   = path.join(BQ.CodeDir, "external")
BQ.SrcDir   = path.join(BQ.CodeDir, "src")

workspace "BlockQuest"
    location (BQ.BuildDir)
    configurations { "Debug", "Dev", "Release" }
    platforms { "x64" }
    architecture "x86_64"
    startproject "Client"

    language "C++"
    cppdialect "C++20"
    staticruntime "Off"
    multiprocessorcompile "On"

    targetdir (path.join(BQ.BuildDir, "bin/%{cfg.buildcfg}-%{cfg.platform}/%{prj.name}"))
    objdir    (path.join(BQ.BuildDir, "obj/%{cfg.buildcfg}-%{cfg.platform}/%{prj.name}"))

    filter "configurations:Debug"
        defines { "BQ_DEBUG=1", "BQ_DEV=1" }
        symbols "On"
        optimize "Off"
        runtime "Debug"

    filter "configurations:Dev"
        defines { "BQ_DEV=1", "NDEBUG" }
        symbols "On"
        optimize "Speed"
        runtime "Release"

    filter "configurations:Release"
        defines { "BQ_SHIPPING=1", "NDEBUG" }
        symbols "Off"
        filter { "configurations:Release", "system:windows" }
            symbols "On" -- a .pdb beside each program, to read players' crash reports with (docs/CRASH_REPORTS.md)
        filter "configurations:Release"
        optimize "Full"
        runtime "Release"

    filter "system:windows"
        systemversion "latest"
        defines { "_CRT_SECURE_NO_WARNINGS", "NOMINMAX", "WIN32_LEAN_AND_MEAN" }

    filter "action:vs*"
        buildoptions { "/utf-8", "/Zc:__cplusplus", "/Zc:preprocessor" }

    filter "system:linux"
        pic "On"

    -- World generation must be bit-identical on every platform: no fused multiply-add
    -- contraction (MSVC /fp:precise already doesn't contract). See docs/decisions/ADR-0006.
    filter "toolset:gcc or toolset:clang"
        buildoptions { "-ffp-contract=off" }

    filter {}

include "premake/deps.lua"

-------------------------------------------------------------------------------
-- Shared: engine-agnostic core (voxel/stamp/item schemas, protocol, VFS, Lua).
-- Must never depend on SDL or graphics.
-------------------------------------------------------------------------------
project "Shared"
    kind "StaticLib"
    bq_strict_warnings()
    files {
        path.join(BQ.SrcDir, "shared/**.h"),
        path.join(BQ.SrcDir, "shared/**.cpp"),
    }
    includedirs { path.join(BQ.SrcDir, "shared") }
    bq_use_shared_deps()

-------------------------------------------------------------------------------
-- Server: headless dedicated server (Windows + Linux).
-------------------------------------------------------------------------------
project "Server"
    kind "ConsoleApp"
    bq_strict_warnings()
    files {
        path.join(BQ.SrcDir, "server/**.h"),
        path.join(BQ.SrcDir, "server/**.cpp"),
    }
    includedirs { path.join(BQ.SrcDir, "shared"), path.join(BQ.SrcDir, "server") }
    links { "Shared" }
    bq_use_shared_deps()
    bq_link_shared_deps()

-------------------------------------------------------------------------------
-- Bots: headless load-test harness, N simulated players over real ENet (Windows + Linux).
-------------------------------------------------------------------------------
project "Bots"
    kind "ConsoleApp"
    bq_strict_warnings()
    files {
        path.join(BQ.SrcDir, "bots/**.h"),
        path.join(BQ.SrcDir, "bots/**.cpp"),
    }
    includedirs { path.join(BQ.SrcDir, "shared") }
    links { "Shared" }
    bq_use_shared_deps()
    bq_link_shared_deps()

-------------------------------------------------------------------------------
-- Cooker: packs assets/ into cache/packs/game.bqpak for Release (Windows + Linux).
-------------------------------------------------------------------------------
project "Cooker"
    kind "ConsoleApp"
    bq_strict_warnings()
    files {
        path.join(BQ.SrcDir, "tools/cooker/**.h"),
        path.join(BQ.SrcDir, "tools/cooker/**.cpp"),
    }
    includedirs { path.join(BQ.SrcDir, "shared") }
    links { "Shared" }
    bq_use_shared_deps()
    bq_link_shared_deps()
    debugdir (BQ.CodeDir)

-------------------------------------------------------------------------------
-- Tests: doctest runner for Shared systems (Windows + Linux).
-------------------------------------------------------------------------------
project "Tests"
    kind "ConsoleApp"
    bq_strict_warnings()
    files {
        path.join(BQ.SrcDir, "tests/**.h"),
        path.join(BQ.SrcDir, "tests/**.cpp"),
    }
    includedirs {
        path.join(BQ.SrcDir, "shared"),
        path.join(BQ.SrcDir, "tests"),
    }
    externalincludedirs { path.join(BQ.ExtDir, "doctest") }
    links { "Shared" }
    bq_use_shared_deps()
    bq_link_shared_deps()
    debugdir (BQ.CodeDir)

-------------------------------------------------------------------------------
-- Client: SDL3 + SDL_GPU game client (Windows).
-------------------------------------------------------------------------------
-------------------------------------------------------------------------------
-- ClientCore: client-side code shared by Client and Editor (Stage 7): the SDL_GPU
-- renderer, embedded fallback shaders, ImGui glue.
-------------------------------------------------------------------------------
if os.target() == "windows" then
project "ClientCore"
    kind "StaticLib"
    bq_strict_warnings()
    files {
        path.join(BQ.SrcDir, "clientcore/**.h"),
        path.join(BQ.SrcDir, "clientcore/**.cpp"),
    }
    includedirs {
        path.join(BQ.SrcDir, "shared"),
        path.join(BQ.SrcDir, "clientcore"),
        path.join(BQ.CodeDir, "embedded"),
    }
    bq_use_shared_deps()
    externalincludedirs { path.join(BQ.ExtDir, "SDL3/include") } -- headers only; the apps link SDL3
    bq_use_imgui()
end

if os.target() == "windows" then
project "Client"
    bq_strict_warnings()
    files {
        path.join(BQ.SrcDir, "client/**.h"),
        path.join(BQ.SrcDir, "client/**.cpp"),
        path.join(BQ.SrcDir, "client/**.rc"),
    }
    includedirs {
        path.join(BQ.SrcDir, "shared"),
        path.join(BQ.SrcDir, "client"),
        path.join(BQ.SrcDir, "clientcore"),
        path.join(BQ.CodeDir, "embedded"),
    }
    resincludedirs { path.join(BQ.SrcDir, "shared") } -- Client.rc reads the version
    links { "ClientCore", "Shared", "imgui" }
    bq_use_shared_deps()
    bq_link_shared_deps()
    bq_use_sdl3()
    bq_use_imgui()
    debugdir (BQ.CodeDir)

    filter "configurations:Debug or configurations:Dev"
        kind "ConsoleApp"   -- keep a console for logs during development
    filter "configurations:Release"
        kind "WindowedApp"
    filter {}
end

-------------------------------------------------------------------------------
-- Editor: the Stage 7 authoring tools (stamps, models, animations) (Windows).
-------------------------------------------------------------------------------
if os.target() == "windows" then
project "Editor"
    bq_strict_warnings()
    files {
        path.join(BQ.SrcDir, "tools/editor/**.h"),
        path.join(BQ.SrcDir, "tools/editor/**.cpp"),
    }
    includedirs {
        path.join(BQ.SrcDir, "shared"),
        path.join(BQ.SrcDir, "clientcore"),
        path.join(BQ.SrcDir, "tools/editor"),
        path.join(BQ.CodeDir, "embedded"),
    }
    links { "ClientCore", "Shared", "imgui", "imguizmo" }
    bq_use_shared_deps()
    bq_link_shared_deps()
    bq_use_sdl3()
    bq_use_imgui()
    bq_use_imguizmo()
    debugdir (BQ.CodeDir)

    filter "configurations:Debug or configurations:Dev"
        kind "ConsoleApp"
    filter "configurations:Release"
        kind "WindowedApp"
    filter {}
end
