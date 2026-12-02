# Stage 5: Dungeons, AI & World Encounters

**Definition of Done:** players can enter an instanced dungeon from a world POI stamp, fight AI
enemies and a Lua-scripted boss encounter, and earn rare crafting materials or gear.

**Decisions with the project owner:**
- instances are realms inside the one server process;
- layouts are assembled from room stamps by seed;
- players stepping into the same portal within ~10 s share an instance (until Stage 6 parties);
- creature archetypes (melee, ranged, caster, support) cast Stage 4 abilities, use A* pathfinding,
  and there is one Lua boss with phases.

## What was built

| Area | Where | Notes |
|---|---|---|
| Realms | `GameServer::Realm`, `ColumnSource` | per-realm world, streamer, nav grid, spawners, effects. Replication, combat and Lua are isolated per realm. `RealmChange` on two channels plus the client `RealmGate` (ADR-0019) |
| Navigation | `bq/nav/NavGrid` | voxel floors, step / ramp-edge / jump / drop edges, no corner cutting, A* with node and radius caps, partial paths, smoothing, 24 searches per tick (ADR-0020) |
| Creature AI | `GameServerAI.cpp` | idle / combat / evade; line-of-sight aggro; group aggro; leash on distance or 8 s without progress; melee, ranged, caster and support roles; Lua `onAggro` / `onTick` / `onDamaged` / `onDeath` / `chooseAbility` |
| One ability pipeline | `GameServerAbilities.cpp` | casting refactored around a `Caster` (player or creature): creatures use cast times, channels, projectiles, ground AoEs, statuses and Lua hooks like players |
| World encounters | `activatePoiSpawners`, `assets/data/spawns` | `mob_spawn` markers spawn camps (bandits and archers), ruins (skeletons), outposts. `dungeon_portal` markers become portals |
| Dungeons | `bq/worldgen/Dungeon`, `GameServerDungeons.cpp` | dungeon data, room-stamp metadata, the layout assembler, `DungeonGenerator`; portals and groups; instance lifecycle; leaving (ADR-0021) |
| Boss encounter | `tickEncounter`, `scripts/bosses/bone_warden.lua` | seal on pull, phases and adds, wipe reset, rewards for everyone, exit portal; encounter Lua API |
| Content | assets | 9 crypt rooms, the `crypt_entrance` overworld stamp, 6 creatures, 8 creature abilities, 2 statuses, 11 blocks, 7 spawn tables, 5 loot tables; Bone Dust, Gravesteel, Warden's Core (relic), Warden's Blade and Warden's Edge, the Lifedrinker affix |
| Protocol v7 | `DungeonMessages`, `ItemMessages` | RealmChange, PortalGroup, EncounterState, CreatureYell, DebugPath; LeaveInstance / JoinInstance |
| Client | `DungeonUI.cpp`, `ClientWorld` | builds dungeons locally from the seed; portal countdown, boss frame, yells, dungeon banner and Leave button, nav-path overlay; `--dungeon ID` offline preview |
| Bots and load | `BotClient`, `run_load_test.ps1 -Dungeon` | bots follow realm changes; half walk into the portal and fight in their instances |

## Tests

| File | Covers |
|---|---|
| `test_nav.cpp` | floors (partials, ramps, head room), straight and smoothed paths, detours and partial paths, steps and ramps without jumping, no 2 m walls, jumps and head room, drops, tunnels, corner cutting, node cap, rebuild on edit |
| `test_dungeon_layout.cpp` | crypt data and rooms load and never appear in the overworld; 150 seeds deterministic, joined door to door, no overlaps, boss last, more than 20 distinct layouts; hash parity; unused doors walled; every room reachable on foot; bad rooms and definitions rejected |
| `test_dungeon_loopback.cpp` | portal group shares an instance and a latecomer gets their own; realm isolation; leaving returns to the portal; empty instances close; the Warden's seal, phase 2 adds, wipe reset, kill, rewards and events; archers kite and shoot; group aggro; leash when out of reach |
| `test_dungeon_messages.cpp` | v7 round trips, malformed packets, the realm gate's rules |
| updated | `test_items` (content counts, relic), `test_stamps` (dungeon rooms excluded), `test_chunk_stream` (include) |

Debug, Dev and Release: 145 test cases, 71,933 assertions, all passing; zero warnings.

## Load test (Release, 128 bots, 90 s, `-Combat -Dungeon`)

| Metric | Result | Target |
|---|---|---|
| tick avg / p99 / max | 6.00 / 15.98 / 51.9 ms | 10 / 25 ms |
| down / up per player | 8.17 / 2.94 KB/s | 32 / 4 KB/s |
| combat | 4,046 casts, 2,658 hits dealt, 1,970 taken, 114 deaths | |
| dungeons | 35 bots in 16 instances at the end | |

PASS. Not every portal bot gets in. Bots walk straight at the portal and some die or get stuck on
the way.

## Bugs found and fixed during the stage

- **Consecutive ramps looked like 1 m jumps** to the nav grid. Comparing centre heights made a ramp
  run rise 1 m per cell. Edges now compare the surfaces where the two cells meet.
- **A creature under a player on a pillar never leashed.** Flat distance said it was in reach.
  Progress and reach now use 3D distance.
- **Dungeon pool parsing iterated a temporary** JSON object (`d.value(...).items()`), so the crypt
  "had no entrance".
- **Room and overworld stamp ids collided** (`crypt_entrance`). The room is now `crypt_antechamber`.

## Deviations from the plan

- **Nav floors are built when first needed,** on the tick thread, from the server's chunks (well
  under a millisecond per column) instead of on job workers. The per-tick search budget bounds the
  cost.
- **Dying in a dungeon respawns you at its entrance** rather than ejecting you, so wipes can retry.
- **Phase 3's Bone Aegis breaks when every archer is dead** (killing the adds is the way to break
  the shield).
- **Bosses drop rare materials, runes and parts** (personal loot), not finished gear. The Warden's
  Edge is crafted from the Warden's Core, in keeping with the gear-crafting pillar.
- **Interactive markers** exist (levers placed, found by scripts with `bq.markers`), but the crypt
  doesn't use them yet.

## Not verified by hand

Everything in STAGE_5_PLAYTEST.md. Checked in the client so far: an offline preview of a crypt
layout renders (the antechamber with its lit portal and torches, the doorway into the next
corridor). Avatars still have no animation (Stage 7).

## Not in this stage

Parties, chat, SQLite and region files (Stage 6). Pathfinding for wide creatures, flying or
swimming. More dungeons and bosses. The Stamp Builder (Stage 7).
