# BlockQuest documentation

## Start here

| Guide | For | Covers |
|---|---|---|
| [ENGINEERING_GUIDE.md](ENGINEERING_GUIDE.md) | engineers and designers | the folders and programs, build and test, how content loads, the Lua reference (every `bq.*` function, event and hook), and step-by-step recipes for blocks, creatures and spawns, loot, crafting, items and gear, abilities and classes, statuses, vendors, dungeons and UI; engine extension points; troubleshooting |
| [ART_GUIDE.md](ART_GUIDE.md) | artists and designers | the assets repository, block textures, POI stamps, models and animations in the Editor, and push checklists |

Both guides follow one worked example that ships in the game: a **wolf den** built from a new
**slate** block, guarded by **wolves** that drop pelts for a **hide wrap** grip. `test_guides`
checks the guides against the shipped files and the engine, and `scripts/check_docs.py` checks
every link in these docs; `scripts/run_tests.ps1` runs both.

## Reference

How the engine works inside. Each page links to the guide for the how-to steps.

**Foundations**

| Doc | What it covers |
|---|---|
| [ARCHITECTURE.md](ARCHITECTURE.md) | Folder layout, Premake targets, module map, server-authority boundary |
| [BUILD.md](BUILD.md) | Prerequisites, setup, build, run and test; every command-line flag; multi-client; Linux |
| [DEPENDENCIES.md](DEPENDENCIES.md) | Pinned third-party versions, licences, how to upgrade |
| [VFS_AND_ASSETS.md](VFS_AND_ASSETS.md) | The VFS: mounts, path resolution, Dev vs Release, `.bqpak` |
| [SCHEMAS.md](SCHEMAS.md) | The voxel bitfield and the chunk, stamp, model and clip binary formats |
| [SHADERS.md](SHADERS.md) | HLSL → DXIL/SPIR-V, SDL_GPU binding rules, embedded fallbacks, adding a shader |

**World**

| Doc | What it covers |
|---|---|
| [WORLD_ENGINE.md](WORLD_ENGINE.md) | Chunks, voxel shapes, meshing, streaming, rendering, lighting, collision and movement |
| [WORLDGEN.md](WORLDGEN.md) | Deterministic terrain: noise, biomes, partial and ramp shaping, caves, trees, features, the world preview |
| [WATER.md](WATER.md) | Lakes and streams, the water levels, server flow, swimming, breath and drowning, drawing water |
| [CLIMBING.md](CLIMBING.md) | Climbable blocks, climbing controls and movement, stamina costs for sprinting and climbing, exhaustion, the stats that change them |
| [STAMPS.md](STAMPS.md) | POI stamp files (text layers, palette, binary bodies, markers), placement, terrain blending |
| [TOWNS.md](TOWNS.md) | Towns and cities: town types, districts and parts, themes, Lua layout scripts and the `ctx` API, the sandbox, founding sites, levelling with many parts, underground towns |
| [TEXTURES.md](TEXTURES.md) | The runtime block atlas, face resolution, hot reload |
| [RENDERING_GRADE.md](RENDERING_GRADE.md) | The HDR scene target and the colour grade pass: exposure, contrast, saturation, tone curve, gamma; `grading.json` |
| [PERSISTENCE.md](PERSISTENCE.md) | The game database, accounts and keys, region files, saving, backups |

**Network**

| Doc | What it covers |
|---|---|
| [NETWORK_PROTOCOL.md](NETWORK_PROTOCOL.md) | ENet channels, the handshake, every message's byte layout, disconnect reasons |
| [NETCODE.md](NETCODE.md) | Server authority, prediction and reconciliation, interpolation, AOI and the snapshot budget, hybrid chunk streaming |
| [LOAD_TESTING.md](LOAD_TESTING.md) | The 128-bot harness, `run_load_test.ps1`, targets, reading the results |

**Gameplay systems**

| Doc | What it covers |
|---|---|
| [ITEMS_AND_CRAFTING.md](ITEMS_AND_CRAFTING.md) | Item instances, inventory, crafting rules, the stat formula, gathering, chests, props |
| [COMBAT.md](COMBAT.md) | Combatants, the damage formula, block and dodge, lag-compensated hits, statuses, death, client feedback |
| [CLASSES_AND_ABILITIES.md](CLASSES_AND_ABILITIES.md) | The class tree, progression, how a cast is validated and resolved |
| [AI_AND_NAVIGATION.md](AI_AND_NAVIGATION.md) | The nav grid and A*, the creature brain, roles, creature hooks, spawn tables, world encounters |
| [DUNGEONS.md](DUNGEONS.md) | Realms, portals and groups, room stamps, layouts, the boss encounter |
| [MODERATION.md](MODERATION.md) | Roles, moderators' commands, mutes, bans, the audit log, the server console, limits and names |
| [SOCIAL.md](SOCIAL.md) | Chat, parties, gold, trades, merchants, duels and the hostility rule |
| [WORLD_MAP_AND_TRAVEL.md](WORLD_MAP_AND_TRAVEL.md) | Bind points, recall, exploration, the world map window and caravans (Stage 10) |
| [SKILLS.md](SKILLS.md) | Gathering and crafting skills (Stage 10): skills.json, the XP curve, where XP comes from |
| [DIALOGUE.md](DIALOGUE.md) | NPC dialogue trees and rumors (Stage 11): data/dialogue, data/rumors, conditions, actions, the dialogue window, leads |
| [FACTIONS.md](FACTIONS.md) | Factions and reputation (Stage 11): factions.json, creature factions, the hostility rule, standing and its tiers |
| [ACHIEVEMENTS.md](ACHIEVEMENTS.md) | Achievements and titles (Stage 15): achievements.json, what counts, stats, titles on nameplates, the Achievements tab |
| [QUESTS.md](QUESTS.md) | Quests attached to NPCs, mobs, blocks and items: the file format, objectives, the dialog and log, saving, messages; Stage 11 organizations, rewards to choose, time limits, chains, escorts and defences |
| [PACKAGING.md](PACKAGING.md) | The zips people download (Stage 17): `package.ps1`, what is inside, players' files, versions, licences |
| [UPDATES.md](UPDATES.md) | Versions (Stage 17): the notice of a new one, servers of another version, publishing |
| [CRASH_REPORTS.md](CRASH_REPORTS.md) | Kept logs and crash reports (Stage 17): where they are, what is in them, reading one, keeping secrets out |
| [HINTS.md](HINTS.md) | Hints for new players (Stage 17): the file format, when each shows, turning them off |
| [SCRIPTING.md](SCRIPTING.md) | The Lua host: sandbox and limits, loading, hot reload, event dispatch |
| [AUDIO.md](AUDIO.md) | Sound events, the mixer, streamed music, music zones (priority, crossfades), the events the game posts |
| [VFX.md](VFX.md) | Particle effects for spells, fire, statuses and hits: the effect format, event names and fallbacks, blend modes, budget and quality, dev flags |

**Content formats, tools and UI**

| Doc | What it covers |
|---|---|
| [MODELS_AND_ANIMATION.md](MODELS_AND_ANIMATION.md) | Primitive models and keyframe clips: nodes, slots, sockets, sets, easing, events, the Animator, how the game picks and plays clips, the starter set, the editing core |
| [TOOLS_EDITOR.md](TOOLS_EDITOR.md) | The Editor: layout, every control and flag, files, undo, the Town tab, the self-test |
| [SETTINGS.md](SETTINGS.md) | The player's settings: every option, `settings.json`, the window, the flags that win over it, how to add one |
| [GAME_UI.md](GAME_UI.md) | The game UI kit: screens and theme JSON, binding from C++, input, scale, offline screenshots |

## History

- [decisions/](decisions/): Architecture Decision Records (ADR-0001 to ADR-0031), the why behind
  the big choices.
- [stages/](stages/): each stage's scope, Definition of Done, evidence and play-test checklists
  (Stages 0–10).
