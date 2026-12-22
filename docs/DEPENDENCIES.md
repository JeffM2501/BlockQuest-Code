# Dependencies

All third-party code is **vendored** in `code/external/`, pinned, and committed (see
[ADR-0001](decisions/ADR-0001-vendored-dependencies.md)). Only what we build or include is kept:
docs, examples, and test suites are stripped.

| Library | Version | Path | Built as | License |
|---|---|---|---|---|
| SDL3 | 3.4.20 (`SDL3-devel-3.4.20-VC.zip`) | `external/SDL3` (include + lib/x64) | prebuilt DLL, Client only ([ADR-0002](decisions/ADR-0002-sdl3-prebuilt.md)) | zlib |
| ENet | 1.3.18 | `external/enet` | premake static lib | MIT |
| Lua | 5.4.9 | `external/lua/src` | premake static lib, compiled **as C++** (minus `lua.c`/`luac.c`) | MIT |
| sol2 | `develop` branch (Nov 2026 snapshot) | `external/sol2/include` | header-only | MIT |
| glm | 1.0.3 | `external/glm` | header-only | MIT |
| EnTT | 3.16.0 (single include) | `external/entt/include` | header-only | MIT |
| Dear ImGui | 1.93.1-docking | `external/imgui` (+ `backends/imgui_impl_sdl3*`, `imgui_impl_sdlgpu3*`) | premake static lib | MIT |
| ImGuizmo | 1.92.5 WIP (CedricGuillemet/ImGuizmo `master`, 2026-11-24; `5b473bc3`) | `external/imguizmo` (`ImGuizmo.h`, `ImGuizmo.cpp`) | premake static lib, Editor only | MIT |
| doctest | 2.5.3 | `external/doctest` | single header, Tests only | MIT |
| nlohmann/json | 3.12.0 | `external/nlohmann/include` | single header | MIT |
| Monocypher | 4.0.2 (`monocypher-4.0.2.tar.gz` from monocypher.org; SHA-256 `38d07179…0879c`) | `external/monocypher` (`monocypher.c`, `monocypher.h`, `LICENCE.md`) | premake static lib (C); the encrypted game session (Stage 16, ADR-0031) | CC0 or 2-clause BSD |
| SQLite | 3.54.1 (`sqlite-amalgamation-3540100.zip`) | `external/sqlite` (`sqlite3.c`, `sqlite3.h`) | premake static lib (C), threadsafe, no extensions (Stage 6A, ADR-0022) | public domain |
| stb_truetype | 1.27 (ImGui 1.93's bundled `imstb_truetype.h`) | `external/stb/stb_truetype.h` | compiled once in `bq/ui/Font.cpp` (`STBTT_STATIC`), Stage 6B | public domain / MIT |
| stb_image | 2.34 | `external/stb` (`stb_image.h` + `stb_image_impl.c`) | premake static lib, PNG only, no stdio (Stage 3) | public domain / MIT |
| stb_vorbis | 1.25 (nothings/stb `master`, 2026-12-07; SHA-256 `97a8febc…b764`) | `external/stb/stb_vorbis.c` | in the `stb` static lib with `STB_VORBIS_NO_STDIO` and `STB_VORBIS_NO_PUSHDATA_API`; `bq/audio/AudioDecoder.cpp` includes it with `STB_VORBIS_HEADER_ONLY` ([AUDIO.md](AUDIO.md)) | public domain / MIT |

Tools:

| Tool | Version | Where | Notes |
|---|---|---|---|
| Premake | 5.0.0 | `code/tools/premake/{windows,linux}` | committed |
| DXC | v1.9.2609 | `cache/tools/dxc` | downloaded by `scripts/setup.ps1` (not committed: ~25 MB) |
| SDL_shadercross | — | `cache/tools/shadercross` (optional) | no official release yet; see [SHADERS.md](SHADERS.md) |

## Notes

- **Lua as C++:** since Stage 3, Lua is compiled as C++ and sol2 is told so
  (`SOL_USING_CXX_LUA=1`), so Lua errors unwind with exceptions instead of `longjmp` and C++
  destructors in bindings run. `SOL_PRINT_ERRORS=0` keeps sol2 from printing errors we already
  log.
- **stb_image:** the plan named 2.30; 2.34 (the current release) was vendored instead.

- **sol2:** release 3.3.0 (2022) fails to build on current MSVC/GCC, so we pin a `develop` snapshot.
  Switch to the next tagged release when one ships.
- **EnTT 4.0** exists. We stay on 3.16 for API stability through the early stages and will reassess
  before Stage 2's ECS-heavy work.

## Upgrading a dependency

1. Download the new release from the project's official GitHub/website into `cache/` (not `code/`).
2. Replace the folder under `external/`, keeping the same trimmed layout.
3. Update this table, regenerate (`scripts/build.ps1`), run `scripts/run_tests.ps1`, and smoke-test the client.
4. Commit the dependency bump on its own, with the version in the message.

## Fonts (in `assets/fonts`, Stage 6B)

| Font | Use | License |
|---|---|---|
| Alegreya Sans (Regular, Bold) | UI body text | SIL Open Font License 1.1 (`AlegreyaSans-OFL.txt`) |
| Cinzel (variable) | titles and banners | SIL Open Font License 1.1 (`Cinzel-OFL.txt`) |
| RPG Awesome | UI icons; `assets/ui/icons.json` (names and code points from its `css/rpg-awesome.css`, downloaded 2026-12-02) | SIL OFL 1.1 (font) / MIT (CSS) |

Downloaded from the google/fonts repository (Alegreya Sans, Cinzel) on 2026-12-02.
