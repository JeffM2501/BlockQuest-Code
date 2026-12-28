-- Reusable premake snippets. Call these inside a `project` block.

-- Our own code: high warnings, warnings as errors.
function bq_strict_warnings()
    warnings "Extra"
    fatalwarnings { "All" }
    filter "action:vs*"
        disablewarnings {
            "4100", -- unreferenced formal parameter (common in interfaces/callbacks)
        }
    -- GCC 13 flags designated initializers that leave members at their defaults
    -- ({.height = HeightLevel::Half}); that's the point of them, and GCC 14+ stopped warning.
    filter "toolset:gcc or toolset:clang"
        disablewarnings { "missing-field-initializers" }
    -- GCC 13 reports GearInstance::uid (initialized to 0) as maybe used uninitialized when a
    -- std::variant holding it is moved through inlined code; a known false positive.
    filter "toolset:gcc"
        disablewarnings { "maybe-uninitialized" }
    filter {}
end

-- Vendored libraries: warnings off. We don't patch third-party code; upgrades are drop-in.
function bq_vendored_warnings()
    warnings "Off"
end

-- Include paths needed by anything that uses Shared's public headers.
function bq_use_shared_deps()
    externalincludedirs {
        path.join(BQ.ExtDir, "enet/include"),
        path.join(BQ.ExtDir, "lua/src"),
        path.join(BQ.ExtDir, "sol2/include"),
        path.join(BQ.ExtDir, "glm"),
        path.join(BQ.ExtDir, "entt/include"),
        path.join(BQ.ExtDir, "nlohmann/include"),
        path.join(BQ.ExtDir, "stb"),
        path.join(BQ.ExtDir, "sqlite"),
        path.join(BQ.ExtDir, "monocypher"),
    }
    defines {
        "GLM_FORCE_DEPTH_ZERO_TO_ONE",
        "GLM_FORCE_RADIANS",
        "SOL_ALL_SAFETIES_ON=1",
        "SOL_USING_CXX_LUA=1", -- Lua is built as C++ (premake/deps.lua)
        "SOL_PRINT_ERRORS=0",  -- ScriptHost logs script errors itself
    }
end

-- Libraries Shared depends on; executables must link them too.
function bq_link_shared_deps()
    links { "enet", "lua", "stb", "sqlite", "monocypher" }
    filter "system:windows"
        files { path.join(BQ.SrcDir, "windows.manifest") } -- UTF-8 file names and flags
        links { "ws2_32", "winmm", "winhttp" }
    filter { "system:windows", "configurations:Release" }
        linkoptions { "/OPT:REF", "/OPT:ICF" } -- a .pdb would turn these off
        linkoptions { "/PDBALTPATH:%_PDB%" } -- the .pdb's name only: its folder names whoever built it
    filter "system:linux"
        linkoptions { "-rdynamic" } -- function names in crash reports (docs/CRASH_REPORTS.md)
        links { "pthread", "dl", "m", "curl" } -- curl: libcurl4-openssl-dev (Stage 16, HttpClient)
    filter {}
end

function bq_use_sdl3()
    local sdl = path.join(BQ.ExtDir, "SDL3")
    externalincludedirs { path.join(sdl, "include") }
    libdirs { path.join(sdl, "lib/x64") }
    links { "SDL3" }
    postbuildcommands {
        '{COPYFILE} "' .. path.join(sdl, "lib/x64/SDL3.dll") .. '" "%{cfg.targetdir}"',
    }
end

function bq_use_imgui()
    externalincludedirs {
        path.join(BQ.ExtDir, "imgui"),
        path.join(BQ.ExtDir, "imgui/backends"),
    }
end

function bq_use_imguizmo()
    externalincludedirs {
        path.join(BQ.ExtDir, "imguizmo"),
    }
end
