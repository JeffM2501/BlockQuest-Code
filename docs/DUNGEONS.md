# Instanced dungeons (Stage 5)

A waiting-room zone in an overworld POI (the `crypt_entrance` stamp) leads into an instance: a private
copy of a dungeon, assembled from room stamps with a fresh seed. Players fight through rooms of
creatures to a Lua-scripted boss whose death pays out rare materials. Code:
- `bq/worldgen/Dungeon` (data, layout, generator);
- `bq/sim/GameServerDungeons.cpp` (entry/exit waiting zones, realms, encounter, Lua);
- `src/client/ClientDungeon.cpp` (messages, yells, nav paths) and `src/client/ui/DungeonScreens.cpp` (the screens).

## Realms (ADR-0019)

One server process hosts the overworld (realm 0) and every running instance as **realms**.

**What each realm has (`GameServer::Realm`):**
- its own column source (`WorldGenerator` or `DungeonGenerator`) and `ServerWorld`;
- its own `ChunkStreamer` and `NavGrid`;
- its own spawners, projectiles, ground AoEs, timers and props.

**Isolation.** Players and combatants carry a realm id, and nothing crosses realms:
- each realm has its own replication grid;
- hits, AoEs, aim rays and soft lock all check the realm;
- Lua queries see only their own realm.

**Moving between realms (`movePlayerToRealm`):**
1. The server interrupts casts and gathering, and drops the player from the old realm's streamer.
2. It sends **RealmChange** on both the Control and the Stream channel.
3. It resets the player's simulation, view and combatant to the new spawn.
4. It adds the player to the new realm's streamer.

**On the client:**
- The client rebuilds its world locally from the RealmChange:
  - a dungeon: from `(dungeon id, seed)`, with the same assembler and generator as the server;
  - the overworld: from the welcome seed.
- Hybrid streaming and hash audits work unchanged.
- A `RealmGate` drops old-realm traffic still in flight on the other channel, and snapshots from
  before the change (see NETCODE.md).

**Instance lifecycle and limits:**
- An instance is created when a portal group launches.
- Its columns generate on demand as players arrive (players wait, frozen, until their ground
  exists).
- It closes `instanceLinger` (60 s) after its last player leaves.
- At most `maxInstances` (32) run at once; past that, the portal refuses with a message.

## Waiting zones and groups

- **Where entry zones come from:**
  - a `dungeon_entry` zone in an overworld POI (`zones: [{ "type": "dungeon_entry", "min": [...], "max": [...], "tag": "<dungeon_id>" }]`), registered when the POI activates (an optional `custom` `"return"` marker places returning players outside the waiting room);
  - `--dungeon-portal <id>` (play tests, load tests), which builds an open-front stone waiting room a few metres north-west of spawn. A list (`crypt,stronghold`) or `all` builds one per dungeon, 8 m apart going west from x = -8 (Stage 15).
- **Forming a group:**
  - Stepping into the `dungeon_entry` zone joins its open group, or starts one, with a 10 s
    countdown (`portalWindow`). The client shows "Entering … in N".
  - Walking out of the zone, dying or disconnecting leaves the group and cancels the countdown.
  - A full group (the dungeon's `max_players`, 5) starts another.
- **Launch:** at 0, the group's members enter **one new instance** together.
- **Parties (Stage 6A, SOCIAL.md):** a leader brings members within 25 m into the group; party
  members join their party's group; a member stepping in while the party is inside goes straight
  to its instance; `JoinInstance` works for party members.
- **Getting out:**
  - Leaving returns you to outside the waiting room you came through. There are three ways:
    stand inside the entrance room's `dungeon_exit` waiting zone for 5 s (`exitWindow`; stepping out
    cancels), use the **Leave dungeon** button (`LeaveInstance`), or stand inside the boss room's
    `dungeon_exit` (`"tag": "cleared"`) waiting zone once the boss has been defeated.
  - Dying inside respawns you at the dungeon's entrance (or press Respawn).
- **Dev:** `JoinInstance <player>` puts you in that player's instance (servers with
  `--dev-commands`).

## Room stamps

Room stamps are ordinary stamps with `"type": "dungeon_room"` and a `room` object. They live in
`assets/stamps/dungeon/` and are never placed in the overworld.

```json
"room": { "role": "combat",
          "doors": [ { "pos": [7, 1, 0], "dir": "N" }, { "pos": [14, 1, 7], "dir": "E" } ] }
```

- **Roles:** `entrance`, `corridor`, `combat`, `treasure`, `boss`.
- **Doors:**
  - A door is a 3 × 3 opening on the matching outer edge (N = -z, E = +x, S = +z, W = -x).
  - `pos` is the bottom-centre voxel, at the first air layer above the floor.
  - Loading checks that each door is on its edge and its opening fits.
- **Markers and zones inside rooms:**
  - `mob_spawn` (spawn table tag);
  - `loot_chest` (becomes the dungeon's chest block);
  - `interactive` (a `lever…` tag places a lever);
  - `custom`: `spawn` (entrance: where players arrive, outside its exit zone); in the boss room,
    `pillar_1..4` (where adds appear) and `reward`;
  - `zones`: `dungeon_exit` (entrance room: always active; boss room with `"tag": "cleared"`: active once the boss dies).
- **Authoring:** in the Editor's Stamp Builder ([ART_GUIDE.md](ART_GUIDE.md#3-poi-stamps),
  [TOOLS_EDITOR.md](TOOLS_EDITOR.md)): set the
  type to `dungeon_room`, pick the role, and place doorways in Door mode. Bodies are text layers
  (ADR-0008), with `anchor.y = 1` so layer 0 is the floor. The Stage 5 generator script for the
  crypt rooms was retired in Stage 7; edit them in the builder.

## Dungeon data (`assets/data/dungeons/<id>.json`)

The fields (`rooms`, `treasure_rooms`, `pool`, the three blocks, `boss`, `rewards`, `script`) are
in [ENGINEERING_GUIDE.md, 5.7](ENGINEERING_GUIDE.md#57-other-systems). Validation checks that:
- an entrance and a boss room exist, and every entrance room defines a `dungeon_exit` zone;
- treasure rooms exist if `treasure_rooms` is above 0;
- every pooled stamp is a `dungeon_room` of that role;
- the blocks exist.

**With the rest of the content** (Stage 15, `dungeonContentError` in `GameContent.cpp`), the game
refuses to load unless:
- **The boss:** `boss` is a creature with `"boss": true`, at the dungeon's `level` up to 5 above.
  A `mob_spawn` in one of its boss rooms has a spawn table with the boss in it.
- **Creatures:** every other creature its rooms can spawn is from 2 below its level to 3 above.
  The Crypt (6) spawns 6 and 7, and the Bone Warden is 10.
- **Rewards and script:** `rewards` and `heroic_rewards` are loot tables, and `script` is there.
- **Entrances:** an overworld stamp (with a placement weight) has a `dungeon_entry` zone tagged
  with its id. Every `dungeon_entry` zone names a dungeon.

**Level:** the dungeon's `level` is shown on the world map beside its portals ("The Sunken Crypt,
6") and in the waiting room's countdown ("Entering The Sunken Crypt (level 6) in 5...").

## Layouts (`assembleDungeon`, ADR-0021)

1. The entrance goes at the origin.
2. A **main chain** of `total − treasure_rooms` rooms grows from it: corridor, combat, corridor, …,
   ending with the boss room. The boss room is therefore always the farthest room.
3. Treasure rooms branch off chain rooms: not the boss room, and the entrance only as a last
   resort.
4. A room attaches through one of its doors to a free door of the previous room, rotated (in
   quarter turns) to face it, cell to cell. It must not overlap any placed room, and must stay
   inside the rock band (y −16..48).
5. Candidates, doors and order are shuffled by a splitmix RNG seeded from `(dungeon id, seed,
   attempt)`. If an attempt fails, the assembler retries, up to 16 attempts.
6. `DungeonGenerator` fills the band with `wall_block` and carves the rooms in, then:
   - walls up every door nothing joined;
   - places chests and levers at their markers.

The crypt (`crypt`) has 9 rooms:
- entrance: antechamber;
- corridors: hall, stairs (half steps and a ramp up a storey), four-way junction;
- combat: ossuary, ledge hall (a ramped dais), chapel;
- treasure: vault;
- boss: arena.

Layouts are 7–9 rooms. Over 150 test seeds they make more than 20 different crypts.

Preview a layout offline with:

```powershell
Client.exe --dungeon crypt --dungeon-seed 3
```

## The boss encounter (`tickEncounter`)

**Pull.** When the boss's brain goes into combat:
- phase 1 starts;
- the boss room's used doorways fill with `barrier` blocks (the seal);
- `OnBossPulled` fires and the dungeon script's `onBossPulled` runs;
- `EncounterState` goes to everyone in the instance, which drives the boss frame (name, phase,
  "sealed").

**Phases.** The boss script sets them with `bq.setPhase`.

**Wipe.** When no living player is left inside the boss room, or the boss leashes:
- the seal opens;
- the boss goes home with full health and its phase reset;
- the adds it summoned are removed;
- `onEncounterReset` runs.

**Kill.** When the boss dies:
- the dungeon is cleared and the seal opens;
- `OnBossDefeated` and `OnDungeonCleared` fire;
- every player in the instance rolls each `rewards` table;
- any `dungeon_exit` zone tagged `"cleared"` in the boss room activates.

**Room cleared.** When the last spawned creature of a room dies (script summons don't count),
`OnRoomCleared` fires.

### The Bone Warden (`scripts/bosses/bone_warden.lua`)

Level 10, 4 400 health (Stage 15 balance; [Balance](#balance)).

| Phase | When | What happens |
|---|---|---|
| 1 | Pull | Cleaving melee swing (telegraphed) and **Cleaving Slam**, a 1.5 s red circle under a player |
| 2 | Below 66% | "Rise, my archers!": a skeleton archer at two of the four pillars |
| 3 | Below 33% | Enrage, archers at the other two pillars, **Bone Aegis** (85% less damage) until every archer is dead, and **Bone Storm**: two circles at each player every 5 s |

The rewards for each player:
- a guaranteed **Warden's Core**: the relic material for the Warden's Blade part of the
  **Warden's Edge** sword;
- two rolls on `warden_spoils`: Gravesteel ingots, the **Lifedrinker** rune, rubies, a hilt.

## The Bandit Stronghold (Stage 15)

`stronghold`, level 12, up to 5 players. Its entrance (`stronghold_entrance`, a log-and-stone
gatehouse guarded by bandits) stands in plains, forest and hills.

**Rooms** (`assets/stamps/dungeon/stronghold_*`): the Crypt's nine room shapes (same doors, floors
and stairs) in a bandit fort's materials. They are stand-ins until the art agent restyles them in
the Stamp Builder.

| Role | Rooms |
|---|---|
| entrance | gate |
| corridor | passage, ramp (a guard on the landing), crossing |
| combat | barracks (two guards), watch hall (firebrands on the ledge), mess hall (the elite) |
| treasure | strongroom (two `stronghold_chest` chests and a guard) |
| boss | lord's hall |

**Creatures** (faction `bandits`, loot `stronghold_trash`):

| Creature | Level | Fights |
|---|---|---|
| Stronghold Cutthroat | 11 | melee |
| Stronghold Crossbowman | 12 | Crossbow Bolt, 20 a shot every 2.6 s from range |
| Stronghold Firebrand | 12 | Fire Flask: a 2.5 m circle that burns, 1.4 s to step out |
| Stronghold Brute | 13 | heavy melee (an ork) |

**Spawn tables:** `stronghold_guard` (cutthroats and crossbowmen), `stronghold_firebrands`,
`stronghold_elite` (a brute, cutthroats and a firebrand), `stronghold_boss`.

### Varrick the Bandit Lord (`scripts/bosses/bandit_lord.lua`)

Level 15, 7 200 health.

| Phase | When | What happens |
|---|---|---|
| 1 | Pull | Heavy blows and **Lord's Sweep**, a 1.3 s red circle around him that dazes |
| 2 | Below 66% | "Guards! To me!": a cutthroat and a crossbowman at two of the pillars |
| 3 | Below 33% | Enrage, the guard at the other two pillars, and a **Powder Keg** at each player every 6 s (1.8 s to move, dazes) |

**Rewards:** two or three rolls on `bandit_lord_spoils` (steel ingots, the Steady and Lifedrinker
runes, rubies and sapphires, 90-160 gold). The strongroom's chests roll `stronghold_chest`.

## The Frozen Barrow (Stage 15)

`barrow`, level 18. Its entrance (`barrow_entrance`, a slate tomb) stands in snow and mountains.
Its rooms (`stamps/dungeon/barrow_*`: tomb door, passage, descent, crossing, burial hall, gallery,
shrine, hoard, throne) are the Crypt's shapes in slate, as stand-ins for the art agent.

| Creature | Level | Fights |
|---|---|---|
| Barrow Thrall | 17 | melee |
| Barrow Bowman | 18 | Rime Arrow, 24 a shot, chills |
| Rime Priest | 18 | Rime Burst: a 2.5 m circle that chills, 1.4 s to step out |
| Barrow Knight | 19 | heavy melee |

### The Frost Wight (`scripts/bosses/frost_wight.lua`)

Level 21, 13 000 health.

| Phase | When | What happens |
|---|---|---|
| 1 | Pull | Heavy blows and **Wight's Cleave**, a 1.3 s red circle around it that chills |
| 2 | Below 66% | "Shards of the barrow, rise!": an **Ice Shard** (level 19, 260 health) at two of the pillars. A shard that dies **shatters**: a circle where it fell, 0.8 s to step off |
| 3 | Below 33% | Enrage, shards at the other two pillars, and **Frozen Floor** under each player every 5 s (1.5 s to move; it holds you 3 s) |

A dead shard can't cast, so the Wight remembers where each of its shards stood and casts the
shatter there when one is gone from its summons.

**Rewards:** `frost_wight_spoils` (gravesteel, sapphires, runes, 140-240 gold); the hoard's
chests roll `barrow_chest`.

## The Dwarven Depths (Stage 15)

`depths`, level 24. Its entrance (`depths_entrance`, a basalt mine head) stands in mountains and
hills. Its rooms (`stamps/dungeon/depths_*`: gate, tunnel, shaft, crossing, workshop, foundry
gallery, hall, vault, forge) are the Crypt's shapes in basalt and granite.

| Creature | Level | Fights |
|---|---|---|
| Deep Miner | 23 | melee |
| Depths Crossbowman | 24 | Heavy Bolt, 30 a shot |
| Forge Priest | 24 | Magma Flask: a 2.5 m circle that burns |
| Iron Sentinel | 25 | heavy melee |

### The Forge Golem (`scripts/bosses/forge_golem.lua`)

Level 27, 19 000 health.

| Phase | When | What happens |
|---|---|---|
| 1 | Pull | Heavy blows and **Forge Slam**, a 1.3 s red circle that dazes |
| 2 | Below 66% | "THE FORGE WAKES.": **Molten Floor** under each player every 6 s (1.6 s to move, burns) |
| 3 | Below 33% | Enrage, an **Iron Sentinel** at two pillars, and the floor runs molten every 4 s, two pools at each player |

**Rewards:** `forge_golem_spoils` (steel, gravesteel, rubies, runes, 200-320 gold); the vault's
chests roll `depths_chest`.

## Heroic

Stage 15 milestone 4. Any dungeon can be run in Heroic by a group whose members are all level 30.

**Choosing it:**
- In the waiting room, the countdown has a **Heroic** button (action `PortalMode`, 1 Heroic, 0
  normal). It shows only when everyone in the group is 30. A party's leader chooses for the party;
  a group with no party in it lets anyone choose. Everyone in the group is told.
- A Heroic group takes only level 30s: a lower player stepping in starts a group of their own, a
  leader doesn't bring them along, and they can't join their party inside a Heroic instance.
- The countdown and the dungeon's banner say "(Heroic)".

**Creatures** (all of them, summons included): raised to level 30. With `k` = 30 / their level,
their health is × `k` × 1.5, their armour and ward × `k`, and everything they deal × `k` (a
`damage_done` of `k` − 1, so fixed ability power scales too). Creatures already 30 or above only
get the 1.5 health.

**The boss's extra mechanic:** boss hooks get `ctx.heroic`. Each boss starts its last phase's
floor hazard early:

| Boss | Heroic |
|---|---|
| The Bone Warden | Bone Storm from phase 2, a circle at each player every 7 s |
| Varrick | Powder Kegs from phase 2, one at each player every 10 s |
| The Frost Wight | Frozen Floor from phase 2, every 7 s, and a shard at every pillar in phases 2 and 3 |
| The Forge Golem | Molten Floor from the pull, every 8 s |

**Rewards:** the normal `rewards` every time. `heroic_rewards` too, **once a day per character
per dungeon** (UTC days, saved in `heroic_lockouts`): a second Heroic clear that day says "You've
had ...'s Heroic rewards today. They return at midnight UTC." Each dungeon's are two tables:
- `<boss>_heroic`: three rolls of the four set seals and gravesteel ingots, and 300-450 gold;
- `<boss>_heroic_rune`: the boss's rune, found nowhere else. Its affix has `"heroic": true`, so
  rolled gear never gets it.

| Rune | Affix | Slots |
|---|---|---|
| Gravewarden's (Bone Warden) | +6 healing power, +20 mana | offhand, helm, chest, legs, amulet |
| Varrick's | +3 damage, +2% crit | weapon, helm, ring, amulet |
| Rimebound (Frost Wight) | +6 spell power, +20 mana | weapon, offhand, helm, ring, amulet |
| Forgeborn (Forge Golem) | +5 armour, +30 health | offhand, helm, chest, legs, boots |

## Balance

Stage 15 milestone 13. `test_encounters.cpp` fights every dungeon boss, normal and Heroic, and
both world bosses with groups of bots at the encounter's level, five times each, and writes
`cache/logs/balance_stage15.md`:

```powershell
cache\build\bin\Dev-x64\Tests\Tests.exe -tc="Encounters: every*" --no-skip
```

`BQ_ENCOUNTER_ONLY=<dungeon or creature id>` runs one encounter, `BQ_ENCOUNTER_RUNS=n` sets the
runs (default 5), and `BQ_ENCOUNTER_DEBUG=1` traces the fight every 5 s and prints the damage
taken by source and each bot's rotation and refusals.

**The groups:**
- per five: a tank (Fighter, Might, Knight at 20), a healer (Cleric or Druid), and three damage
  dealers from Pyromancer, Assassin, Frostweaver, Mercenary, Archer and Ranger;
- talents, and gear of the level's metal: copper, oak and leather below 10; iron to 15; steel,
  pine and wolf leather to 21; gravesteel from 22. Tanks carry a shield;
- groups of five or fewer are a party; more is a raid of parties;
- they play to a plan: the tank opens alone for 3 s, damage dealers hold back on the boss above
  80% of the tank's threat, ranged and healers stand 7-9 m off, everyone steps out of telegraphs,
  melee take the adds, and the healer keeps the tank above 90% and the others above 80%.

**The bands** (the median of the five runs): most runs won; a dungeon boss in 1 to 4 minutes
(Heroic 1 to 5: Heroic is harder by its mechanics, not its length); a world boss in 2 to 10; at
most two deaths in a group of five, or a quarter of a raid.

| Encounter | Level | Fighters | Wins | Time | Deaths |
|---|---|---|---|---|---|
| The Sunken Crypt | 6 | 5 | 4 of 5 | 76 s | 1 |
| The Sunken Crypt (Heroic) | 30 | 5 | 5 of 5 | 75 s | 1 |
| The Bandit Stronghold | 12 | 5 | 5 of 5 | 64 s | 1 |
| The Bandit Stronghold (Heroic) | 30 | 5 | 5 of 5 | 75 s | 0 |
| The Frozen Barrow | 18 | 5 | 5 of 5 | 67 s | 0 |
| The Frozen Barrow (Heroic) | 30 | 5 | 5 of 5 | 96 s | 1 |
| The Dwarven Depths | 24 | 5 | 4 of 5 | 82 s | 0 |
| The Dwarven Depths (Heroic) | 30 | 5 | 4 of 5 | 139 s | 2 |
| The Elder Dragon | 30 | 10 | 5 of 5 | 235 s | 0 |
| The Elder Dragon | 30 | 20 | 5 of 5 | 181 s | 0 |
| The Ancient Golem | 30 | 10 | 5 of 5 | 370 s | 0 |
| The Ancient Golem | 30 | 20 | 5 of 5 | 160 s | 0 |

**What changed to get there:** the bosses had a third to a half of the health they needed (groups
killed them in 20-40 s), and two waves of four adds wiped groups. Boss health: the Warden 2 400 →
4 400, Varrick 3 300 → 7 200, the Wight 4 400 → 13 000, the Golem 5 600 → 19 000, the Elder
Dragon 40 000 → 160 000, the Ancient Golem 48 000 → 150 000. The Wight's damage 58 → 50; the
world bosses' 120 → 180 and 110 → 160. Each dungeon boss calls two adds in phase 2 and two more at
the other pillars in phase 3, not four and four (the Wight keeps four a phase in Heroic).
Varrick's Heroic kegs come every 10 s, not 8. The skeleton archer's Bone Arrow no longer bleeds.

Bots aren't players: they don't interrupt, kite or use cooldowns well. The bands are a floor
that bosses must clear, and play tests set the feel.

## Lua API for encounters

See SCRIPTING.md:
- `bq.now`, `bq.getPhase`, `bq.setPhase`;
- `bq.say`;
- `bq.spawnCreature`, `bq.summons`;
- `bq.markers`, `bq.playersNear`;
- `bq.telegraph`.

## Tests

- `test_dungeon_layout.cpp`:
  - the data loads;
  - the content checks above, on the shipped data and on a crypt changed one key at a time (Stage 15);
  - for every dungeon (Stage 15), 150 seeds are deterministic, joined door to door and never overlap, with the boss room last;
  - generator hash parity;
  - unused doors are walled;
  - every room is reachable on foot;
  - bad room stamps and dungeon definitions are rejected;
  - the Bandit Stronghold's, Frozen Barrow's and Dwarven Depths' data, and that worlds place their
    entrances;
  - every dungeon's Heroic rewards and rune, and `heroic_lockouts` saved and loaded.
- `test_dungeon_loopback.cpp`, with bots over ENet:
  - a portal group shares an instance and a latecomer gets their own;
  - realms don't see each other;
  - leaving returns to the portal;
  - empty instances close;
  - the Warden's pull, seal, phase 2 adds, wipe reset, kill, rewards and `OnDungeonCleared`;
  - every dungeon (Stage 15, `--dungeon-portal all`, port 27360): walk into its waiting room, its
    boss notices you in the boss room, its death clears it and pays out, and the boss room's exit
    returns you beside that waiting room;
  - Varrick (port 27361): the pull, the guard at two thirds, the enrage and powder at one third,
    and the kill's rewards;
  - the Frost Wight (port 27362): its shards, a killed shard shattering where it fell, the
    enrage and Frozen Floor, and the kill;
  - the Forge Golem (port 27363): Molten Floor from two thirds, the enrage, two sentinels and two
    pools a player from one third, and the kill;
  - Heroic (port 27364): refused outside a waiting room and below level 30; at 30 every creature is
    30 and the Wight has 1.5 × its scaled health; Frozen Floor in phase 2; the rune; and a second
    clear the same day without the Heroic rewards.
- `test_encounters.cpp` (Stage 15 milestone 13; [Balance](#balance)):
  - a group of five clears the Crypt's boss at level 6 (port 27373);
  - skipped in the normal run (`--no-skip`, port 27374): every dungeon boss, normal and Heroic,
    and both world bosses at 10 and 20 fighters, five times each, against the bands.
- `test_dungeon_messages.cpp`:
  - the v7 messages round-trip;
  - the realm gate drops in-flight old-realm traffic.
