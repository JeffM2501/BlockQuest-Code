# Creature AI and navigation (Stage 5)

Creatures are server-side combatants (see COMBAT.md) with a `Creature` brain. Each tick the brain
picks a target, maybe casts an ability, and steers along a path on its realm's nav grid using the
same character controller as players. Code: `bq/nav/NavGrid`, `bq/sim/GameServerAI.cpp`.

## Navigation (`bq/nav/NavGrid`, ADR-0020)

The world is a grid of 1 m cells. Each (x, z) column of cells stores up to 4 **floors**. A floor
is the top of a solid block with at least 1.8 m of free space above it.
- Partial-height blocks and ramps count as floors. A ramp's floor height is its height at the
  cell centre.
- Plants and other non-solid blocks are walked through.
- **Water** ([WATER.md](WATER.md#creatures-and-the-nav-grid)): a floor under more than 0.5 m of water
  (`maxWade`) isn't a floor, so creatures never path into lakes and stop at the shore. Shallower
  water is walkable at +2 per step (`wadeCost`); `wetAt()` reports it. Creature spawners over water
  move to the nearest dry ground.

**Moving to one of the 8 neighbouring cells:**

| Move | Allowed when | Cost |
|---|---|---|
| Walk | The two surfaces meet within 0.5 m where the cells touch. For ramps this is the edge height, so two ramps in a row join up. 0.25 / 0.5 m steps are climbed without jumping, as the character controller does. | 1 (1.41 diagonally) |
| Jump | A rise of up to 1 m, with head room above both floors | +2 |
| Drop | Down at most 3 m, with room to walk off the ledge | +0.5 per metre |
| Diagonal | Only steps (no jumps or drops), and both side cells must be passable, so paths never cut corners | |

**How the grid is built and searched:**
- Floors are computed for a whole 32 × 32 column the first time a search touches it.
- Each column is cached until its version changes (any block edit) or it unloads. Columns the
  server hasn't loaded count as impassable.
- **A\*** uses the octile heuristic.
  - It is capped by `maxNodes` (2048 for creatures) and `maxRadius` (the leash + 16 m).
  - If the goal can't be reached, it returns the path to the closest cell it found (`partial`).
  - Paths are smoothed by skipping ahead to the farthest waypoint reachable in a straight line,
    checked along the centre line and both shoulders.
- **Budget:** 24 searches per server tick across all creatures. A creature that misses out keeps
  its old path and tries again next tick.

## The brain (`GameServerAI.cpp`)

**States:** `Idle` (home, or patrolling within `patrol_radius`) → `Combat` → `Evade` (walking home).

**Aggro.** A creature aggroes on any of these:
- the nearest living player it can see within `aggro_radius` (line of sight from its eyes);
- being hit by a player;
- another creature of its **group** aggroing.

A group is a POI's whole camp, or one dungeon room. Every creature of the group that is idle comes
too.

**Target.** It picks, in order:
1. a taunt;
2. the current target, while valid;
3. the highest threat (damage × the ability's threat);
4. the nearest visible player.

**Leash.** The creature gives up, goes `Evade` and walks home at 1.6× speed (immune, healed on
arrival) when either:
- it is more than `leash_radius` from home; or
- it has gone 8 s without getting closer to its target, measured in 3D. A creature standing under
  a player on a pillar has not reached them.

If it can't find a way home either, after 15 s it's put back at home.

**Roles** (the creature data's `"ai"`):

| Role | Behaviour |
|---|---|
| `melee` | Paths to the target. A telegraphed swing (the Stage 4 wind-up) lands on whoever is still in its arc. |
| `ranged` | Paths until it is within `preferred_range` and has line of sight. Backs away 4 m when a player gets within `flee_range`. Shoots its abilities. |
| `caster` | Like ranged. Its spells have cast bars, and a stun or silence interrupts them. |
| `support` | Heals or shields the most hurt ally creature within 25 m (itself included), also between fights. |

**Abilities.** Creatures list ability ids (`abilities`). Each entry can set:
- `weight`;
- `min_range`;
- `below_health`: only cast when the creature's health is under this fraction (for support
  creatures, the ally's health).

They go through **the same pipeline as players** (`creatureCast` → `beginAbility` /
`executeAbility`):
- cast times, channels and interrupts;
- melee arcs, projectiles, ground AoEs and statuses;
- Lua hooks.

The differences for creatures:
- no resource cost;
- no lag compensation;
- the target comes from the brain, so the soft lock checks only range and line of sight, not the
  aim cone;
- a creature's ground AoE lands on its target.

Mob-only abilities are in `assets/data/abilities/creatures.json`.

## Lua hooks (creature `script`)

`ctx = { creature, id, phase, health (0..1), ... }`

| Hook | When | Extra ctx |
|---|---|---|
| `onAggro` | Idle → Combat | `target` |
| `onTick` | Every 0.5 s while alive | `target` |
| `onDamaged` | It takes damage | `source`, `amount` |
| `onDeath` | It dies | `killer` |
| `chooseAbility` | When it could cast | `target`. Return `{ "ability_id" }`, `{ "none" }` to cast nothing, or nothing to let the weighted pick decide. |

See SCRIPTING.md for the API boss scripts use (`bq.setPhase`, `bq.spawnCreature`, `bq.telegraph`,
...).

## Creature data

Every creature field (stats, attack timing, `ai` role, `abilities` with weights, ranges and
health gates, `patrol_radius`, `elite` / `boss`, `model`, `clips`), with defaults and load errors,
is in [ENGINEERING_GUIDE.md, 5.2](ENGINEERING_GUIDE.md#52-creatures-and-ai). The roles above read
`ai`, `preferred_range` / `flee_range`, `spell_power` and `healing_power`.

## World encounters

- **Spawn tables.** A `mob_spawn` marker's `tag` names a spawn table in `assets/data/spawns`. The
  table gives creature ids with weights, a `count` (or a `[min, max]` range), a `spread` and an
  optional `respawn_seconds`. Each creature gets its own spawner.
- **Overworld POIs.** POIs within 96 m of a player activate once:
  - their spawners join the overworld;
  - their `dungeon_portal` markers become portals;
  - the whole POI is one aggro group.

  The real server does this by default; `--no-poi-creatures` turns off the creatures (not the
  portals). Shipped tables:
  - `bandit` (camps: bandits and archers);
  - `skeleton` (ruins);
  - `wolf` (outpost; a brute stand-in until there are animals).
- **Spawners.** They spawn only where the server has the ground loaded. Creatures in unloaded
  columns stand frozen until a player comes back.

## Debugging

- Servers started with `--debug-paths` (Dev) send each creature's path to nearby clients when it
  is computed.
- With "Creature nav paths" on in the F3 Debug window (the default), the client draws the paths as cyan lines.
- `play_test.bat` turns this on.

## Tests

- `test_nav.cpp`:
  - floors, partials and ramps;
  - straight and smoothed paths;
  - detours through gaps and partial paths;
  - 0.25 / 0.5 m steps and ramps without jumping, and no 2 m walls;
  - jumps and head room, 3 m and 5 m drops, tunnel clearance;
  - corner cutting, the node cap, rebuilding on edits.
- `test_dungeon_loopback.cpp`:
  - an archer backs off and shoots;
  - a bandit brings its distant group-mate;
  - a skeleton that can't reach a player on a pillar gives up and walks home.
- `test_dungeon_layout.cpp`: every room of three crypt layouts is reachable on foot from the
  entrance.
