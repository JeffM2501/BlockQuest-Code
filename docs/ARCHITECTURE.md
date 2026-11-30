# Architecture

## Workspace folders

| Folder | Version control | Contents | Rule |
|---|---|---|---|
| `code/` | Git (GitHub) | Source, `premake5.lua`, scripts, docs, vendored libs, embedded fallbacks | Stays lightweight: no bulk content, no generated files |
| `assets/` | Git + LFS | Data definitions, Lua scripts, stamps, textures, models, animations, audio | Everything shipped as game content |
| `cache/` | None | Build output, compiled shaders, cooked packs, downloaded tools, logs | Safe to delete; scripts regenerate it |

Executables never hard-code these paths. They go through the Asset Loader (see
[VFS_AND_ASSETS.md](VFS_AND_ASSETS.md)).

## Premake targets

| Project | Kind | Depends on | Platforms | Notes |
|---|---|---|---|---|
| `enet`, `lua` | static lib | — | Win, Linux | vendored C sources |
| `imgui` | static lib | SDL3 headers | Win | core + SDL3 / SDL_GPU backends |
| `Shared` | static lib | enet, lua, glm, EnTT, sol2, json | Win, Linux | **never** includes SDL |
| `Server` | console app | Shared | Win, Linux | headless dedicated server |
| `Client` | console (Debug/Dev) / windowed (Release) | Shared, SDL3, imgui | Win | game client |
| `Tests` | console app | Shared, doctest | Win, Linux | unit + loopback integration tests |
| `Tools` | — | — | — | added in Stage 7 (or earlier per tool) |

Configurations: **Debug** (`BQ_DEBUG`, `BQ_DEV`), **Dev** (optimized + `BQ_DEV`: loose files, asserts,
hot-reload hooks), and **Release** (`BQ_SHIPPING`: packed assets). Our own code builds at `/W4 /WX`
(`-Wall -Wextra -Werror`). Vendored code builds with warnings off.

## Source layout (`code/src`)

```
shared/bq/
  core/     Types, Log, Assert, Clock, CommandLine, BinaryIO, Hash, Platform
  vfs/      VirtualPath, FileSource (Loose/Memory/Pack), Vfs, PathConfig, AssetSystem, FileWatcher
  schema/   Voxel, Chunk, Stamp, Entity (EnTT components), Definitions (game/blocks/items)
  net/      Protocol, NetLibrary, ServerHost, ClientConnection
  script/   LuaState (sandboxed sol2 wrapper)
  game/     GameContent (loads data defs + computes content hash)
server/     main, ServerApp (fixed-rate tick loop)
client/     main, ClientApp (SDL loop + overlay), gpu/Renderer (SDL_GPU), EmbeddedAssets
tests/      doctest suites
```

`ServerHost` and `ClientConnection` live in **Shared**, not in the apps. That lets the
loopback tests and the Stage 2 headless bot harness reuse the real networking code without SDL.

## Authority boundary

- **Server** owns all gameplay state: the world, entities, inventories, combat, and Lua gameplay scripts.
  Clients send intents (Stage 2+) and receive replicated state filtered by area of interest.
- **Client** renders, predicts, and interpolates. It runs Lua only for UI/VFX hooks (Stage 3+).
- **Content agreement:** both sides load `assets:/data` through the VFS. The client sends the
  content hash in `ClientHello`, and the server rejects any mismatch (`ContentMismatch`).

## Hot loops vs scripting

Voxel meshing, chunk streaming, collision, and replication stay in C++. Lua (sandboxed: no
`io`/`os`/`package`/`debug`, text chunks only) covers high-level gameplay: item effects, abilities,
AI behaviours, and dungeon triggers. In Stage 0, Lua only proves the embedding and VFS loading
(`assets/scripts/hello.lua`).

## Server loop

`ServerApp::run` runs a fixed timestep (default 20 Hz from `game.json`, overridable with
`--tick-rate`). The network is serviced every loop iteration so handshakes aren't quantized to ticks.
The simulation runs in `tick()`. If the loop falls more than 5 ticks behind, it logs an overrun and
resyncs instead of spiralling. Ctrl+C or SIGTERM disconnects all clients with `ServerShutdown`.
