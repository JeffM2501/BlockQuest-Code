-- Vendored third-party libraries built as static libs.
-- Versions are pinned in docs/DEPENDENCIES.md.

group "External"

project "enet"
    kind "StaticLib"
    language "C"
    bq_vendored_warnings()
    local dir = path.join(BQ.ExtDir, "enet")
    files { path.join(dir, "*.c"), path.join(dir, "include/enet/*.h") }
    includedirs { path.join(dir, "include") }
    filter "system:linux"
        defines { "HAS_SOCKLEN_T=1", "HAS_POLL=1", "HAS_FCNTL=1", "HAS_INET_PTON=1", "HAS_INET_NTOP=1",
                  "HAS_MSGHDR_FLAGS=1", "HAS_GETADDRINFO=1", "HAS_GETNAMEINFO=1" }
    filter {}

-- Lua is compiled as C++ so its errors are C++ exceptions: an error raised while a C++ binding
-- (sol2) is on the stack unwinds destructors instead of longjmp-ing over them.
project "lua"
    kind "StaticLib"
    language "C++"
    compileas "C++"
    bq_vendored_warnings()
    local dir = path.join(BQ.ExtDir, "lua/src")
    files { path.join(dir, "*.c"), path.join(dir, "*.h") }
    removefiles { path.join(dir, "lua.c"), path.join(dir, "luac.c") }
    -- A fixed string-hash seed (Lua 5.4 randomises it per state): table iteration order is then the
    -- same on every machine, which the town layout scripts rely on (docs/TOWNS.md). The odd form
    -- turns the call luai_makeseed(L) into the constant 0x5EED.
    defines { "luai_makeseed=0x5EEDu+0*sizeof" }
    filter "system:linux"
        defines { "LUA_USE_LINUX" }
    filter {}

project "stb"
    kind "StaticLib"
    language "C"
    bq_vendored_warnings()
    local dir = path.join(BQ.ExtDir, "stb")
    files { path.join(dir, "stb_image_impl.c"), path.join(dir, "stb_image.h"), path.join(dir, "stb_vorbis.c") }
    -- stb_vorbis: Ogg Vorbis for bq/audio (decodes from memory; no FILE* or push API).
    defines { "STB_VORBIS_NO_STDIO", "STB_VORBIS_NO_PUSHDATA_API" }

-- SQLite amalgamation (Stage 6 persistence, ADR-0022). Threadsafe build; the server uses one
-- connection on its database thread.
project "sqlite"
    kind "StaticLib"
    language "C"
    bq_vendored_warnings()
    local dir = path.join(BQ.ExtDir, "sqlite")
    files { path.join(dir, "sqlite3.c"), path.join(dir, "sqlite3.h") }
    defines { "SQLITE_THREADSAFE=1", "SQLITE_DEFAULT_WAL_SYNCHRONOUS=1", "SQLITE_OMIT_LOAD_EXTENSION",
              "SQLITE_OMIT_DEPRECATED", "SQLITE_DQS=0" }

-- Monocypher 4 (Stage 16, ADR-0031): X25519, EdDSA and XChaCha20-Poly1305 for the encrypted
-- game session. One C file; CC0 or 2-clause BSD.
project "monocypher"
    kind "StaticLib"
    language "C"
    bq_vendored_warnings()
    local dir = path.join(BQ.ExtDir, "monocypher")
    files { path.join(dir, "monocypher.c"), path.join(dir, "monocypher.h") }

if os.target() == "windows" then
project "imgui"
    kind "StaticLib"
    bq_vendored_warnings()
    local dir = path.join(BQ.ExtDir, "imgui")
    files {
        path.join(dir, "*.cpp"), path.join(dir, "*.h"),
        path.join(dir, "backends/imgui_impl_sdl3.*"),
        path.join(dir, "backends/imgui_impl_sdlgpu3*"),
    }
    includedirs { dir, path.join(dir, "backends"), path.join(BQ.ExtDir, "SDL3/include") }

project "imguizmo"
    kind "StaticLib"
    bq_vendored_warnings()
    local dir = path.join(BQ.ExtDir, "imguizmo")
    files {
        path.join(dir, "ImGuizmo.cpp"), path.join(dir, "ImGuizmo.h"),
    }
    includedirs { dir, path.join(BQ.ExtDir, "imgui") }
end

group ""
