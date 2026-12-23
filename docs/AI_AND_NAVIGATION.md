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
  - Creatures search with `arriveBeside`: a cell sharing a side with the goal counts as reaching
    it. A goal whose own cell is taken (a lamp post or stall on a road node) used to cost a full
    2048-node search, every time.
  - The column a search last looked at is kept for that search, since nearly every neighbour is
    in it.
  - Paths are smoothed by skipping ahead to the farthest waypoint reachable in a straight line,
    checked along the centre line and both shoulders.
- **Budget:** 24 searches per server tick across all creatures. A creature that misses out keeps
  its old path and tries again next tick. Since Stage 16 the tick's work is capped too, at 10,000
  nodes (about 6 ms): a search counts the nodes it expands, plus 1,300 for each nav column it's the
  first to touch. Building one takes 0.7 ms (2.3 before it skipped runs of the same solid block), and
  after a server start every creature's first searches build them.
- **When to search again:** when the goal moves more than 2 m, when the path is used up, or,
  once a second, while chasing a target (its goal drifts), while stuck, or with no way yet. A path
  to a goal that hasn't moved is kept: walkers (wandering mobs, townsfolk) don't search again each
  second. Before Stage 12 they did, and with 550 creatures around 128 players the budget was spent
  every tick (5 ms of a 12 ms tick; [LOAD_TESTING.md](LOAD_TESTING.md#reading-the-server-csv)).
- **No way closer.** When a search finds nothing (or the creature is at the end of a partial
  path), it stops instead of walking straight at the goal. A chaser searches again at most once a
  second; a walker (chasing nobody) waits 3 s, since its goal is far or walled off and each such
  search spends `maxNodes`. Townsfolk give up on such a goal at once rather than after 10 s.
- **Jumping.** A creature jumps when the next waypoint is a block up, or when it's stuck, but only
  if `NavGrid::canJumpTo` says the cell ahead is a jump edge (a cardinal neighbour 0.5–1 m up, with
  head room). It never hops at a wall, counter or fence it can't clear.

## The brain (`GameServerAI.cpp`)

**States:** `Idle` (home, or patrolling within `patrol_radius`) → `Combat` → `Evade` (walking home).

**Aggro.** A creature aggroes on any of these:
- the nearest living player it can see within `aggro_radius` (line of sight from its eyes) that
  it's hostile to;
- being hit by a player, or by a guard (Stage 11);
- another creature of its **group** aggroing;
- guards only (Stage 11, [FACTIONS.md](FACTIONS.md#guards)): the nearest monster of an enemy
  faction it can see within `aggro_radius`, looked for twice a second when no player is in reach.

A melee swing lands on every enemy player in its arc and on its target if that's a creature.

**Scripts (Stage 11):** `bq.attack(creature, target)` starts a fight with any target it's hostile
to, and `bq.moveTo` moves its home so it walks somewhere and leashes from there. A `passive`
creature never takes a target at all: it walks home (or where `bq.moveTo` sent it) whatever hits
it ([QUESTS.md](QUESTS.md#escort-and-defend)).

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
  - their `dungeon_entry` zones become dungeon waiting rooms;
  - the whole POI is one aggro group.

  The real server does this by default; `--no-poi-creatures` turns off the creatures (not the
  portals). Shipped tables:
  - `bandit` (camps: bandits and archers);
  - `skeleton` (ruins);
  - `wolf` (outpost; a brute stand-in until there are animals).
- **Spawners.** They spawn only where the server has the ground loaded. Creatures in unloaded
  columns stand frozen until a player comes back.

## Wandering mobs

Creatures that roam the world, spawned near players from the biome's mob table
(`GameServerWander.cpp`). The real server has them; `--no-wandering-mobs` turns them off (test
servers start with them off).

**The biome decides.** Each biome in `assets/data/worldgen/biomes.json` lists its mobs (this is
the plains entry's `mobs`):

```json
"mobs": { "density": 1.0,
  "surface": [
    { "creature": "wolf", "weight": 3, "count": [1, 3] },
    { "creature": "bandit", "weight": 1, "count": [1, 2] },
    { "creature": "bandit_archer", "weight": 1 }
  ],
  "cave": [
    { "creature": "skeleton", "weight": 3, "count": [1, 2] },
    { "creature": "brute", "weight": 1 }
  ] }
```

| Key | Meaning |
|---|---|
| `density` | × `per_player`: how many may be about in this biome (default 1; 0 = none) |
| `surface` | mobs on the ground, in the open |
| `cave` | mobs in the caves under this biome |
| `creature` | a creature id; content loading refuses npcs, dummies and unknown ids |
| `weight` | the odds: its weight over the sum of the list's weights (default 1) |
| `count` | how many spawn together, `n` or `[min, max]` (1–8, default 1) |
| `min_distance` | Stage 14: only where the spot is at least this many metres from the world's centre (default 0) |
| `min_depth` | Stage 14, `cave` only: only where the spot is at least this many metres under the surface (default 0) |

With the plains table above, a surface spawn is a wolf pack 3 times in 5, bandits 1 in 5 and an
archer 1 in 5. Entries whose `min_distance` or `min_depth` the spot doesn't reach are left out,
and the rest share the odds (`pickBiomeMob`).

**Levels 21-30 (Stage 14 milestone 10).** The tougher creatures are only far out or deep down:

| Where | Creature (level) | Needs |
|---|---|---|
| Snow | Rime Stalker (21), Glacier Ogre (25) | 600 m, 1 000 m |
| Mountains | Storm Archer (22), Storm Reaver (24) | 600 m, 1 000 m |
| Desert | Tomb Guardian (23), Dune Sorcerer (26) | 600 m, 1 000 m |
| Every biome's caves | Deep Troll (27), Deep Wight (28), Bone Colossus (30) | 24 m, 32 m, 44 m deep |

They follow the level 11-18 creatures' curve (melee: health 34 × level + 30, armour 3 × level +
6, damage 2.3 × level + 4, 13 XP a level; archers about 0.72 of the health and 0.63 of the
armour; casters 27 health and 3 ward a level, spell power 1.2 a level, 14 XP a level). The Bone
Colossus has 1.2 × the health and XP. They drop `remote_drops` or `deep_drops`: gold, gravesteel,
gems and the four [set seals](ITEMS_AND_CRAFTING.md#gear-sets). The Storm Archer shoots Storm
Arrows (34 damage).

**How they spawn.** Every few seconds (`interval`, randomised ±50 %) the server tries a spawn for
each overworld player, if fewer than `per_player` × the biome's `density` wanderers are within
`despawn` of them:
- the spot is `spawn_min`–`spawn_max` metres away, on loaded ground with room to stand and no
  water, and not that close to any other player;
- **never in or near a town**: not within `town_margin` of a town's square (mountain holds
  included). POIs (camps, ruins, crypts) are fine;
- a player more than `cave_depth` under the surface is **in a cave**: the spawn then looks for a
  cave floor within 10 m of the player's height, at least 3 m under the surface, and uses the
  biome's `cave` list. Otherwise it uses the `surface` list;
- the biome **at the spot** picks the list, so a player on a border meets both biomes' mobs;
- a group (`count` > 1) shares an aggro group; followers stand within 2 m of the first.

**How they roam.** A wanderer has no fixed home: it walks a leg of up to `roam` metres in a random
direction, pauses, and walks on, so it drifts, across biome borders too. A leg that would end within
8 m of a town turns round. Followers keep within 3 m of their leader while it lives. In a fight the
leash works as usual, measured from where the fight began.

**How they leave.** A wanderer with no player within `despawn` metres, and not fighting, is
removed. Killed ones don't come back; new ones spawn instead.

The settings are `game.json` `"wandering_mobs"`:

| Key | Default | Meaning |
|---|---|---|
| `per_player` | 6 | wanderers near one player at most (× the biome's `density`; 0–64) |
| `spawn_min`, `spawn_max` | 28, 64 | metres from the player (min ≥ 8, max ≤ 256) |
| `despawn` | 112 | removed beyond this from every player (more than `spawn_max`) |
| `interval` | 6 | seconds between attempts per player (≥ 0.5) |
| `town_margin` | 48 | metres around a town's square kept clear |
| `roam` | 12 | metres per leg (≥ 1) |
| `cave_depth` | 8 | metres under the surface that count as a cave (≥ 2) |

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
