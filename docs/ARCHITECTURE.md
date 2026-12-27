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
| `Shared` | static lib | enet, lua, glm, EnTT, sol2, json, sqlite | Win, Linux | **never** includes SDL |
| `Server` | console app | Shared | Win, Linux | headless dedicated server |
| `ClientCore` | static lib | Shared, SDL3 headers, imgui | Win | client-side code shared by Client and the Stage 7 Editor: the SDL_GPU renderer, embedded fallback shaders, ImGui glue |
| `Client` | console (Debug/Dev) / windowed (Release) | ClientCore, Shared, SDL3, imgui | Win | game client |
| `Bots` | console app | Shared | Win, Linux | load-test harness: N simulated players over real ENet |
| `Cooker` | console app | Shared | Win, Linux | packs `assets/` into `cache/packs/game.bqpak` for Release (Stage 6A) |
| `Tests` | console app | Shared, doctest | Win, Linux | unit + loopback integration tests |
| `Editor` | console (Debug/Dev) / windowed (Release) | ClientCore, Shared, SDL3, imgui | Win | Stage 7: the authoring tools (stamps, models, animations) in one window (TOOLS_EDITOR.md) |

Configurations: **Debug** (`BQ_DEBUG`, `BQ_DEV`), **Dev** (optimized + `BQ_DEV`: loose files, asserts,
hot-reload hooks), and **Release** (`BQ_SHIPPING`: packed assets). Our own code builds at `/W4 /WX`
(`-Wall -Wextra -Werror`). Vendored code builds with warnings off.

## Source layout (`code/src`)

```
shared/bq/
  core/     Types, Log, Assert, Clock, CommandLine, BinaryIO, Hash, Sha256, Platform, JobSystem,
            FrameWatch (what a slow frame or tick spent its time on)
  ui/       Font (stb_truetype, atlas), TextEdit, Ui (nodes, layout, input, JSON, draw list), SoftRaster (Stage 6B)
  persist/  Database (SQLite), IoThread, CharacterStore (accounts, characters, world state), RegionFile (Stage 6A)
  vfs/      VirtualPath, FileSource (Loose/Memory/Pack), Vfs, PathConfig, AssetSystem, FileWatcher
  schema/   Voxel, Chunk (compact storage), Stamp, Entity (EnTT components), Definitions
  world/    WorldCoords (+ VoxelSampler), VoxelShapes (shape geometry), BlockRegistry
  worldgen/ Noise, WorldGenData, TerrainShaper, StampLibrary (+ layer cooker), StampPlacer,
            WorldGenerator, WorldPreview, TownData (town types, themes), TownPlanner (sites and
            sandboxed Lua layouts; TOWNS.md)
  mesh/     ChunkMesher (greedy + shape templates + AO + sky visibility)
  physics/  VoxelCollision, CharacterController
  sim/      GameServer (authoritative session; GameServerItems: actions, inventory/stats/appearance
            sync, Lua API; GameServerWorld: gathering, chests, props), ServerWorld, PlayerSim,
            Replication (AOI), ChunkStreamer, Prediction, Interpolation, EventBus, BotClient,
            NodeIndex (bots: where nodes are); Stage 4-6A: GameServerCombat / Abilities / AI /
            Dungeons / Character / Social (chat, parties, duels) / Economy (gold, trades, vendors);
            GameServerQuests (the quest log, dialogs, progress and rewards; QUESTS.md)
  net/      Protocol, GameMessages, ItemMessages (v4 gameplay), QuestMessages (v15), NetLibrary, ServerHost, ClientConnection
  quest/    Quests (quest definitions from data/quests, and the quest log's rules; QUESTS.md)
  items/    ItemData (materials, parts, gear, items, affixes, recipes, loot), Inventory, Crafting
            (crafting rules + stat pipeline)
  render/   AtlasPacker (PNG decode, atlas packing, block texture lookup; client uses it)
  model/    Model (BQMD primitive models: nodes, sockets, node sets, evaluation, JSON), Animation
            (BQAN clips, sampling, blending, events, Animator), ModelDraw (primitive meshes,
            instances, face texture atlas), AvatarAnim (model / clip library, clip choice,
            per-avatar animator), ModelIcon (CPU item pictures and the face preview) (Stage 7)
  edit/     EditDocument (snapshot undo), StampDocument, StampPreview, ModelDocument, AnimDocument, VfxDocument, TownDocument, QuestDocument: the
            Editor's documents, headless and tested (Stage 7)
  audio/    AudioDecoder (WAV), Mixer (voices, buses, fades, 3D), AudioEngine (the sound manager:
            events, sound cache, streamed music), AudioDefs, MusicZones (AUDIO.md)
  vfx/      VfxDefs (effect files: parse, check, bindings and fallbacks), ParticleSystem (pooled
            simulation, budget, draw lists, lights), ParticleAtlas (sprite packing) (VFX.md)
  script/   ScriptHost (sandboxed Lua: limits, environments, events, hooks, hot reload), LuaState
  game/     GameContent (loads data defs, worldgen data and stamps; computes content hash), AssetCooker
server/     main, ServerApp (fixed-rate loop around sim::GameServer, stats CSV/summary, --gen-preview)
bots/       main (load-test harness)
client/     main, ClientApp (SDL loop, player, overlay, bench), ClientNet (online session, avatars,
            player glow lights), ClientModels (Stage 7: animated models, gear on sockets,
            first-person arms, slot pictures, hot reload), ClientGameplay (inventory mirror, actions,
            interaction), ClientCombat, ClientDungeon, ClientSocial (their messages and the
            world marks; the ImGui screens were removed in Stage 7),
            GameUi (the game UI: input, reload, scale, screenshots) + ui/ (HudUi, InventoryUi,
            CraftingUi, CharacterUi, DungeonScreens, SocialScreens, QuestUi, UiHelpers),
            world/ClientWorld (local or server-driven streaming), audio/AudioDevice + ClientAudio
            (the SDL audio output, the listener, music zones, sound hooks), ClientVfx (particle
            effects: game hooks, attached effects, block fires, quality, F3 panel)
clientcore/ gpu/Renderer (device and frame, frame capture, RendererWorld: chunks and atlas,
            RendererEntities, RendererModels: instanced primitive models, RendererParticles, RendererSigns: town signpost faces, RendererUi: the game UI and the world marks pass; WorldMarks: depth-tested quest marks and rings), EmbeddedAssets, ImGuiGlue, ViewCamera
            (Stage 7: shared with the Editor; a lens offset centres the view between docked panels)
tools/cooker/ the asset cooker (Stage 6A)
tools/editor/ the Editor (Stage 7): EditorApp (window, docking, menus, files, camera input),
            EditorTool, StampTool (the Stamp Builder), ModelTool (the Model Builder), AnimTool
            (the Animation Editor), VfxTool (the VFX tab), TownTool (the Town tab), Tools (file helpers), EditorDraw, Gizmo, SelfTest (--selftest, --dump, --import)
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
  Since Stage 2, clients send only input commands and receive replicated state filtered by area of
  interest. The server decides which chunk columns each client has (see [NETCODE.md](NETCODE.md)).
- **Client** renders, predicts its own movement (replayed against server snapshots), and
  interpolates everyone else. It generates terrain locally only for columns the server announces,
  verified by hash. It runs Lua only for UI/VFX hooks (Stage 3+), and for town layouts, which are
  worldgen: both sides run them identically ([ADR-0030](decisions/ADR-0030-town-layouts-in-lua-on-both-sides.md)).
- **Content agreement:** both sides load `assets:/data` and `assets:/stamps` through the VFS. The
  client sends the content hash in `ClientHello`, and the server rejects any mismatch
  (`ContentMismatch`). With the same seed and content, both generate the same world (ADR-0006).

## Hot loops vs scripting

Voxel meshing, chunk streaming, collision, and replication stay in C++. Lua (sandboxed: no
`io`/`os`/`package`/`debug`, text chunks only) covers high-level gameplay: item effects, abilities,
AI behaviours, and dungeon triggers. Since Stage 3 the server runs gameplay scripts through
`ScriptHost` (events and item/affix hooks, see [SCRIPTING.md](SCRIPTING.md)), with instruction
and memory limits so a bad script can't stall a tick. Town layout scripts are the one place
worldgen calls Lua: a fresh, closed state per town, run on a chunk worker the first time the
town is needed ([TOWNS.md](TOWNS.md#the-sandbox-and-its-limits)).

Background work (chunk generation, meshing) runs on `JobSystem` workers. Jobs only read immutable,
shared data (`shared_ptr<const ColumnData>`, the const generator) and hand results back through a
mutex-guarded queue that the main thread drains once per frame.

The authoritative session (`sim::GameServer`) lives in Shared so the dedicated server, the loopback
test and tools run identical code; `ServerApp` is only config, the fixed-rate loop and metrics output.

## Server loop

`ServerApp::run` runs a fixed timestep (default 20 Hz from `game.json`, overridable with
`--tick-rate`). The network is serviced every loop iteration so handshakes aren't quantized to ticks.
The simulation runs in `tick()`. If the loop falls more than 5 ticks behind, it logs an overrun and
resyncs instead of spiralling. Ctrl+C or SIGTERM disconnects all clients with `ServerShutdown`.
