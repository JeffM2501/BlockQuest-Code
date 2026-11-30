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
  core/     Types, Log, Assert, Clock, CommandLine, BinaryIO, Hash, Platform, JobSystem
  vfs/      VirtualPath, FileSource (Loose/Memory/Pack), Vfs, PathConfig, AssetSystem, FileWatcher
  schema/   Voxel, Chunk (compact storage), Stamp, Entity (EnTT components), Definitions
  world/    WorldCoords (+ VoxelSampler), VoxelShapes (shape geometry), BlockRegistry
  worldgen/ Noise, WorldGenData, TerrainShaper, StampLibrary (+ layer cooker), StampPlacer,
            WorldGenerator, WorldPreview
  mesh/     ChunkMesher (greedy + shape templates + AO + sky visibility)
  physics/  VoxelCollision, CharacterController
  net/      Protocol, NetLibrary, ServerHost, ClientConnection
  script/   LuaState (sandboxed sol2 wrapper)
  game/     GameContent (loads data defs, worldgen data and stamps; computes content hash)
server/     main, ServerApp (fixed-rate tick loop, world generator, --gen-preview)
client/     main, ClientApp (SDL loop, player, overlay, bench), world/ClientWorld (streaming),
            gpu/Renderer (SDL_GPU: sky, chunk meshes, lights), EmbeddedAssets
tests/      doctest suites (+ TestWorld.h fixed content for golden tests)
```

World generation, the mesher, collision and the character controller also live in **Shared**:
the server runs the same generator (Stage 2 streams its chunks), and movement is a pure function
the server can run authoritatively while the client replays it for prediction. The mesher is in
Shared only so it can be unit-tested; the server never calls it.

`ServerHost` and `ClientConnection` live in **Shared**, not in the apps. That lets the
loopback tests and the Stage 2 headless bot harness reuse the real networking code without SDL.

## Authority boundary

- **Server** owns all gameplay state: the world, entities, inventories, combat, and Lua gameplay scripts.
  Clients send intents (Stage 2+) and receive replicated state filtered by area of interest.
- **Client** renders, predicts, and interpolates. It runs Lua only for UI/VFX hooks (Stage 3+).
- **Content agreement:** both sides load `assets:/data` and `assets:/stamps` through the VFS. The
  client sends the content hash in `ClientHello`, and the server rejects any mismatch
  (`ContentMismatch`). With the same seed and content, both generate the same world (ADR-0006).

## Hot loops vs scripting

Voxel meshing, chunk streaming, collision, and replication stay in C++. Lua (sandboxed: no
`io`/`os`/`package`/`debug`, text chunks only) covers high-level gameplay: item effects, abilities,
AI behaviours, and dungeon triggers. So far Lua only proves the embedding and VFS loading
(`assets/scripts/hello.lua`).

Background work (chunk generation, meshing) runs on `JobSystem` workers. Jobs only read immutable,
shared data (`shared_ptr<const ColumnData>`, the const generator) and hand results back through a
mutex-guarded queue that the main thread drains once per frame.

## Server loop

`ServerApp::run` runs a fixed timestep (default 20 Hz from `game.json`, overridable with
`--tick-rate`). The network is serviced every loop iteration so handshakes aren't quantized to ticks.
The simulation runs in `tick()`. If the loop falls more than 5 ticks behind, it logs an overrun and
resyncs instead of spiralling. Ctrl+C or SIGTERM disconnects all clients with `ServerShutdown`.
