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
    links { "enet", "lua", "stb", "sqlite" }
    filter "system:windows"
        links { "ws2_32", "winmm" }
    filter "system:linux"
        links { "pthread", "dl", "m" }
    filter {}
end

function bq_use_raylib()
    local rl = path.join(BQ.ExtDir, "raylib/src")
    externalincludedirs {
        rl,
        path.join(rl, "external/glfw/include"),
    }
    defines {
        "PLATFORM_DESKTOP_GLFW",
        "GRAPHICS_API_OPENGL_43",
    }
    links { "raylib", "opengl32", "gdi32", "user32", "shell32" }
    -- raylib static lib embeds stb_image/stb_vorbis (also in stb.lib) and defines CloseWindow (also in user32.lib).
    filter "action:vs*"
        linkoptions { "/FORCE:MULTIPLE" }
    filter {}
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
