# BlockQuest documentation

Living documentation, updated as each stage lands. Stage 8 consolidates it into
`ENGINEERING_GUIDE.md` and `ART_GUIDE.md`.

| Doc | What it covers |
|---|---|
| [ARCHITECTURE.md](ARCHITECTURE.md) | Folder layout, Premake targets, module map, server-authority boundary |
| [BUILD.md](BUILD.md) | Prerequisites, setup, generate/build/run/test, multi-client, Linux |
| [DEPENDENCIES.md](DEPENDENCIES.md) | Pinned third-party versions, licenses, how to upgrade |
| [VFS_AND_ASSETS.md](VFS_AND_ASSETS.md) | Asset Loader / VFS: mounts, path resolution, Dev vs Release, `.bqpak` |
| [SCHEMAS.md](SCHEMAS.md) | Voxel bitfield, chunk/stamp binary formats, JSON definitions |
| [WORLD_ENGINE.md](WORLD_ENGINE.md) | Chunks, voxel shapes, meshing, streaming, rendering, lighting, collision & movement |
| [WORLDGEN.md](WORLDGEN.md) | Deterministic terrain: noise, biomes, partial/ramp shaping, caves, trees, world preview |
| [STAMPS.md](STAMPS.md) | POI stamps: text-layer authoring, palette, markers, placement, terrain blending |
| [NETWORK_PROTOCOL.md](NETWORK_PROTOCOL.md) | ENet channels, handshake, every message's byte layout, disconnect reasons |
| [NETCODE.md](NETCODE.md) | Server authority, prediction/reconciliation, interpolation, AOI + snapshot budget, hybrid chunk streaming |
| [LOAD_TESTING.md](LOAD_TESTING.md) | The 128-bot harness, `run_load_test.ps1`, targets, reading the results |
| [SHADERS.md](SHADERS.md) | HLSL → DXIL/SPIR-V pipeline, SDL_GPU binding rules, embedded fallbacks |
| [TEXTURES.md](TEXTURES.md) | Block textures: files and ids, face keys, the runtime atlas, hot reload, art guide draft |
| [ITEMS_AND_CRAFTING.md](ITEMS_AND_CRAFTING.md) | Item data, inventory, crafting, stats, gathering, chests, props, adding content |
| [SCRIPTING.md](SCRIPTING.md) | Lua sandbox and limits, events, hooks, server API, hot reload |
| [COMBAT.md](COMBAT.md) | Combatants, damage formula, block / dodge, lag-compensated hits, statuses, death, creatures, HUD |
| [CLASSES_AND_ABILITIES.md](CLASSES_AND_ABILITIES.md) | Class tree, progression, ability / status / creature data, Lua ability hooks and combat API |
| [AI_AND_NAVIGATION.md](AI_AND_NAVIGATION.md) | Nav grid and A*, the creature brain, roles, creature abilities and hooks, spawn tables |
| [DUNGEONS.md](DUNGEONS.md) | Realms, portals and groups, room stamps, dungeon data, layouts, the boss encounter |
| [PERSISTENCE.md](PERSISTENCE.md) | The game database, accounts and keys, region files, saving, backups |
| [GAME_UI.md](GAME_UI.md) | The game UI kit: screens and theme JSON, binding from C++, input, scale, offline screenshots |
| [MODELS_AND_ANIMATION.md](MODELS_AND_ANIMATION.md) | Primitive models and keyframe clips (Stage 7): formats, sockets, slots, easing, events, the Animator, the editing core |
| [TOOLS_EDITOR.md](TOOLS_EDITOR.md) | The Editor (Stage 7): layout, controls, files, undo, flags, the self-test |
| [SOCIAL.md](SOCIAL.md) | Chat, parties, gold, trades, merchants, duels and the hostility rule |
| [decisions/](decisions/) | Architecture Decision Records (ADRs) |
| [stages/](stages/) | Per-stage scope, Definition of Done and evidence |
