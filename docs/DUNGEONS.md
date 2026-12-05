# Instanced dungeons (Stage 5)

A dungeon portal in an overworld POI (the `crypt_entrance` stamp) leads into an instance: a private
copy of a dungeon, assembled from room stamps with a fresh seed. Players fight through rooms of
creatures to a Lua-scripted boss whose death pays out rare materials. Code:
- `bq/worldgen/Dungeon` (data, layout, generator);
- `bq/sim/GameServerDungeons.cpp` (portals, realms, encounter, Lua);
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

## Portals and groups

- **Where portals come from:**
  - a `dungeon_portal` marker in an overworld POI, whose `tag` is the dungeon id (registered when
    the POI activates);
  - `--dungeon-portal <id>` (play tests, load tests), which builds a frame a few metres north-west
    of spawn.
- **Forming a group:**
  - Stepping within 1.6 m of the marker joins the portal's open group, or starts one, with a 10 s
    countdown (`portalWindow`). The client shows "Entering … in N".
  - Walking 3 m away, dying or disconnecting leaves the group.
  - A full group (the dungeon's `max_players`, 5) starts another.
- **Launch:** at 0, the group's members enter **one new instance** together.
- **Parties (Stage 6A, SOCIAL.md):** a leader brings members within 25 m into the group; party
  members join their party's group; a member stepping in while the party is inside goes straight
  to its instance; `JoinInstance` works for party members.
- **Getting out:**
  - Leaving returns you to just in front of the portal you came through. There are three ways:
    walk into the exit portal in the entrance room, use the **Leave dungeon** button
    (`LeaveInstance`), or step into the portal that opens where the boss fell.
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
- **Markers inside rooms:**
  - `mob_spawn` (spawn table tag);
  - `loot_chest` (becomes the dungeon's chest block);
  - `dungeon_portal` (the entrance's exit portal);
  - `interactive` (a `lever…` tag places a lever);
  - `custom`: `spawn` (entrance: where players arrive); in the boss room, `pillar_1..4` (where
    adds appear), `reward` and `exit` (the portal that opens on the kill).
- **Authoring:** in the Editor's Stamp Builder ([TOOLS_EDITOR.md](TOOLS_EDITOR.md)): set the
  type to `dungeon_room`, pick the role, and place doorways in Door mode. Bodies are text layers
  (ADR-0008), with `anchor.y = 1` so layer 0 is the floor. The Stage 5 generator script for the
  crypt rooms was retired in Stage 7; edit them in the builder.

## Dungeon data (`assets/data/dungeons/<id>.json`)

| Field | |
|---|---|
| `id`, `name`, `level`, `max_players` | |
| `rooms: { min, max }`, `treasure_rooms` | rooms in a layout, entrance, boss and treasure included |
| `pool` | room stamp ids per role (corridor and combat can stand in for each other) |
| `wall_block`, `chest_block`, `portal_block`, `barrier_block` | the rock rooms are carved into, chests, portals, the boss seal |
| `boss` | creature id: its death clears the dungeon |
| `rewards` | loot tables every player in the instance rolls when the boss dies (personal loot) |
| `script` | dungeon Lua hooks: `onBossPulled`, `onEncounterReset`, `onRoomCleared`, `onCleared` |

Validation checks that:
- an entrance and a boss room exist;
- treasure rooms exist if `treasure_rooms` is above 0;
- every pooled stamp is a `dungeon_room` of that role;
- the blocks exist.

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
   - places chests, portal blocks and levers at their markers.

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
- an exit portal opens at the boss room's `exit` marker.

**Room cleared.** When the last spawned creature of a room dies (script summons don't count),
`OnRoomCleared` fires.

### The Bone Warden (`scripts/bosses/bone_warden.lua`)

| Phase | When | What happens |
|---|---|---|
| 1 | Pull | Cleaving melee swing (telegraphed) and **Cleaving Slam**, a 1.5 s red circle under a player |
| 2 | Below 66% | "Rise, my archers!": a skeleton archer at each of the four pillars |
| 3 | Below 33% | Enrage, more archers, **Bone Aegis** (85% less damage) until every archer is dead, and **Bone Storm**: two circles at each player every 5 s |

The rewards for each player:
- a guaranteed **Warden's Core**: the relic material for the Warden's Blade part of the
  **Warden's Edge** sword;
- two rolls on `warden_spoils`: Gravesteel ingots, the **Lifedrinker** rune, rubies, a hilt.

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
  - 150 seeds are deterministic, joined door to door and never overlap, with the boss room last;
  - generator hash parity;
  - unused doors are walled;
  - every room is reachable on foot;
  - bad room stamps and dungeon definitions are rejected.
- `test_dungeon_loopback.cpp`, with bots over ENet:
  - a portal group shares an instance and a latecomer gets their own;
  - realms don't see each other;
  - leaving returns to the portal;
  - empty instances close;
  - the Warden's pull, seal, phase 2 adds, wipe reset, kill, rewards and `OnDungeonCleared`.
- `test_dungeon_messages.cpp`:
  - the v7 messages round-trip;
  - the realm gate drops in-flight old-realm traffic.
