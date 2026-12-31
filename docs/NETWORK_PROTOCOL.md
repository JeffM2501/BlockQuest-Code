# Network protocol (v7)

ENet over UDP, default port **27015**. Code: `src/shared/bq/net/`: the handshake in `Protocol.h`, the in-session messages in `GameMessages.h`, the Stage 3 gameplay messages in `ItemMessages.h`, the Stage 4 combat messages in `CombatMessages.h`, and the Stage 5 dungeon messages in `DungeonMessages.h`.
How the messages are used is in [NETCODE.md](NETCODE.md).

## Channels

| # | Name | Delivery | Use |
|---|---|---|---|
| 0 | Control | reliable, ordered | handshake, entity spawn/despawn, server corrections, gameplay (actions, inventory, stats, appearance) |
| 1 | State | unreliable **sequenced** (late packets dropped) | input batches (C→S), snapshots (S→C) |
| 2 | Stream | reliable, ordered | chunk streaming: column info, chunk data, unloads, requests, block updates |

## Packet format

Each packet is a `u8 MessageType` followed by a little-endian `BinaryWriter` payload. Decoders
reject wrong types, truncated packets, trailing bytes, out-of-range counts and non-finite floats.
A peer that sends an unknown message type after the handshake is disconnected with `BadMessage`.

### Handshake

| Type | Id | Direction | Payload |
|---|---|---|---|
| `ClientHello` | 1 | C→S | `u32 protocolVersion, u64 contentHash, str playerName (≤32), u8 streamRadius, u8 hasDebugSpawn, f32 spawnX, f32 spawnZ, u8 accountKey[32]` (v8), `str sessionToken` (≤256, v30) |
| `ServerWelcome` | 2 | S→C | `u32 clientId, u32 tickRate, u64 serverTick, u64 worldSeed, str serverName, u16 entityId, f32 spawn[3], f32 spawnYaw (v37), f32 aoiRadius, u8 streamRadius, u8 allowFly` |
| `ServerReject` | 3 | S→C | `u32 reason, str message` |
| `ClientKeyExchange` | 4 | C→S | `u32 protocolVersion, u8 ephemeral[32]` (v29, the client's first message) |
| `ServerKeyExchange` | 5 | S→C | `u8 ephemeral[32], u8 identity[32], u8 signature[64]` (v29) |

The server reads the protocol version first (`peekHelloVersion`, from `ClientKeyExchange` or an
older client's plain `ClientHello`), so a client with a different layout still gets
`VersionMismatch` rather than `BadMessage`. The debug spawn is honoured only
by servers started with `--allow-debug-spawn` (the bot harness and tests).

**Account key (v8, ADR-0023).**
- The first key a name connects with claims it.
- After that, the name is refused with `NameTaken` unless the hello carries the same key.
- A name that is already in the world is refused with `AlreadyOnline`, unless its player left during a fight:
  then it is picked up again ([COMBAT.md](COMBAT.md#leaving-during-a-fight)).
- The server checks the key before the online check, so a stranger can't tell whether the owner is
  online.
- The client keeps its key in `cache/client/identity/<host>_<port>.key`. Bots derive theirs from
  their name.

### In-session messages (v3)

| Type | Id | Channel | Payload | Size |
|---|---|---|---|---|
| `InputBatch` | 10 | State, C→S | `u32 firstSeq, u8 n (≤12), u16 turned, u16 keys, n × {u16 yaw if its bit in turned is set, i8 moveX, i8 moveY, u8 buttons if its bit in keys is set}`; what is left out is as in the command before (v38) | 10-55 |
| `Snapshot` | 11 | State, S→C | `u32 serverTick, u32 lastInputSeq, f32 selfPos[3], f32 selfVel[3], u8 selfFlags, SelfVitals (17 B, v6), u16 n, n × EntityUpdate` | 53 + 14n |
| `EntitySpawn` | 12 | Control | `u16 id, u8 kind (1 player, 2 creature), str name, u32 colour (RGBA), f32 pos[3], u16 yaw, u32 archetype, u8 level, u8 health, u8 state` (last four v6) | ~37 |
| `EntityDespawn` | 13 | Control | `u16 id` | 3 |
| `ColumnInfo` | 14 | Stream | `i32 cx, i32 cz, u32 version, u8 hasHashes [, 8 × u64 chunk hash]` | 14 / 78 |
| `ChunkData` | 15 | Stream | a `BQCH` chunk blob (RLE, includes its coordinate) | ~30 B – 10 KB |
| `ColumnUnload` | 16 | Stream | `u16 n, n × {i32 cx, i32 cz}` | 3 + 8n |
| `ChunkRequest` | 17 | Stream, C→S | `i32 cx, i32 cy, i32 cz` | 13 |
| `ServerCorrection` | 18 | Control | `f32 pos[3], u32 inputSeq` | 17 |

**EntityUpdate (14 bytes):**

| Field | Encoding |
|---|---|
| `u16 id` | entity id |
| `i24 x`, `i24 z` | 1/32 m, range ±262 km |
| `i16 y` | 1/32 m, range ±1024 m |
| `u8 yaw` | 1/256 turn |
| `u8 flags` | onGround, flying, sprinting; v11: climbing, the wall side (2 bits), jump lock ([CLIMBING.md](CLIMBING.md#network-protocol-v11-v13)); v13: auto-climb. The auto-climb bit (1 << 7) only means that while climbing: on a dead creature it is v22's "lootable", on a living player who isn't climbing "checking a corpse" (they crouch; clients up to 0.17.3 ignore it) |
| `u8 health` | v6: fraction of max health, 0..255 (0 = dead) |
| `u8 state` | v6: casting, blocking, dodging, stunned, dead, wind-up (telegraph), in combat; v11: exhausted |

**SelfVitals (v10, 19 bytes):** `u16 health, maxHealth, stamina, maxStamina, mana, maxMana, u8 state,
u8 dodgeSteps, u8 dodgeCooldown, i8 dodgeDirX, i8 dodgeDirZ, u8 breath, u8 maxBreath` - bars, plus
the dodge state at `lastInputSeq` so prediction replays exactly what the server did. Rooted players
also get the stunned bit here (the client stops predicting movement). `breath` (v10) is the air
left as a fraction of 255 and `maxBreath` the whole seconds of a full breath ([WATER.md](WATER.md)).

- **Absolute values:** positions are absolute rather than deltas, so a lost snapshot never corrupts later ones.
- **Exact own state:** the receiving player's own state uses exact `f32`s, because reconciliation replays from it.

**Input commands** are sampled at 60 Hz:
- `yaw` is `u16` (1/65536 turn);
- `moveX`/`moveY` run from −127 to 127;
- `buttons` are jump, sprint, flyUp, flyDown, fly, and (v6) block and dodge (one command per dodge).

`cmds[i]` has sequence number `firstSeq + i`. Each batch repeats the newest 6 commands, so up to two
consecutive lost batches lose no input.

**Chunk hash:** FNV-1a over the chunk's voxel bits in index order (`Chunk::contentHash`). It
depends only on content, not on the coordinate or the storage mode.

### Gameplay messages (v4, Stage 3)

`str` is a `u16` length plus bytes; ids are at most 64 bytes. All on reliable channels.

| Type | Id | Channel | Payload |
|---|---|---|---|
| `PlayerAction` | 20 | Control, C→S | `u32 requestId, u8 kind, u8 ni (≤16), ni × i32, u8 ns (≤4), ns × str` |
| `ActionResult` | 21 | Control | `u32 requestId, u8 ok, str message (≤256)` |
| `InventoryState` | 22 | Control, owner | `u8 n, n × {u8 ref, Slot}`: every non-empty slot, on join |
| `InventoryDelta` | 23 | Control, owner | same layout: only changed slots (empty slots included) |
| `PlayerStats` | 24 | Control, owner | `u8 n (≤64), n × {str stat, f32 value}`: final stats |
| `GatherProgress` | 25 | Control, owner | `i32 x, y, z, f32 progress, f32 seconds, u8 state (0 active, 1 done, 2 cancelled), str message` |
| `BlockUpdate` | 26 | Stream | `i32 x, y, z, u32 voxel` (17 bytes) |
| `EntityAppearance` | 27 | Control | `u16 id, u32 glow RGBA, f32 glowRadius, u8 n (≤9), n × {u8 slot, u32 gear, u8 upgrade, u8 np, np × {u32 part, u32 material}}`, then the look (v14) and `str tag` (≤4, a player's company tag for the nameplate, v19), `u32 mount` (v26) and `str title` (≤24, the title worn, v28) |
| `ServerMessage` | 28 | Control | `str text (≤512)`: a toast |
| `ActionBarState` | 29 | Control, owner | `u8 n (= 12), n × {u8 kind (0 empty, 1 action, 2 item), str id}` (v5): the whole bar, on join and after each accepted edit; an empty slot has an empty id |

**Slot:** `u8 kind`: 0 empty; 1 stack `{str item, str variant, u16 count}`; 2 gear
`{u64 uid, str gear, u8 np, np × {str slot, str part, str material}, u8 na (≤2), na × str affix, u8 upgrade (≤5)}`.
Slot refs: 0–35 bag, 100–108 equipment.

**Action kinds and arguments** (`ints` / `strs`):

| Kind | Id | Arguments |
|---|---|---|
| Move | 1 | from, to, count (0 = all) |
| Equip / Unequip | 2 / 3 | bag slot / equipment ref |
| Discard | 4 | slot, count (0 = all) |
| Refine | 10 | strs: recipe |
| CraftPart | 11 | strs: part, material |
| Assemble | 12 | ints: bag slot per part slot (−1 = empty optional); strs: gear |
| Upgrade | 13 | gear ref |
| Affix | 14 | gear ref, rune slot |
| GatherStart / GatherStop | 20 / 21 | x, y, z / — |
| UseBlock | 22 | x, y, z (loot chests; blocks with quests, v15) |
| PlaceProp | 23 | bag slot, x, y, z |
| PickupProp | 24 | x, y, z |
| Talk | 25 | npc entity: its quest dialog, else its shop (v15; the client's E on an NPC) |
| UseItem | 26 | bag slot: read an item that gives a quest (v15) |
| Bind | 27 | npc entity (its creature `binds`): respawn at the player's spot ([WORLD_MAP_AND_TRAVEL.md](WORLD_MAP_AND_TRAVEL.md#bind-points); v17) |
| SetBarSlot | 30 | ints: bar slot 0–11; strs: kind (`""`, `"action"`, `"item"`), id (v5) |
| SwapBarSlots | 31 | bar slot a, bar slot b (v5) |
| Respawn | 40 | — (only when dead) (v6) |
| SpawnCreature | 41 | strs: creature id; Dev servers (`--dev-commands`) (v6) |
| ChooseClass | 42 | strs: starter class (once; Dev servers may change it) (v6) |
| ChooseSpec | 43 | strs: specialization at its unlock level (v6): a tier 2 under the class, or a tier 3 under the chosen tier 2 (v21) |
| TalentLearn | 179 | strs: talent id: one more rank (v21) |
| TalentReset | 180 | ints: what (0 talents, 1 talents and the tier 3 choice, 2 everything from tier 2), the gold the window showed: at the Guildmaster offering resets, or anywhere with Dev commands (v21) |
| SetLevel / ResetClass | 44 / 45 | ints: level / —; Dev servers (v6) |
| ReturnToSpawn | 48 | back to the world spawn point, leaving a dungeon; Dev servers (v9, no version bump: older servers answer "unknown action") |
| SetTimeOfDay | 49 | ints: hour, minute: set the world clock (everyone gets `WorldTime`); Dev servers (v12) |

Every action gets exactly one `ActionResult`. Inventory, stats and appearance changes follow in
the same tick. Ids in `EntityAppearance` are 32-bit FNV-1a hashes of the item data ids
(`ItemDatabase::hashId`); content loading rejects collisions. `EntityAppearance` is sent right
after the `EntitySpawn` for anyone entering a player's area of interest, and to every observer
when equipment changes. `BlockUpdate` is sent to clients that already have the column, which
then count as up to date (ADR-0013).

### Combat messages (v6, Stage 4)

Ability, status and class ids are 32-bit FNV hashes (like appearance). See COMBAT.md.

| Type | Id | Channel | Payload |
|---|---|---|---|
| `CastRequest` | 40 | Control, C→S | `u32 seq, u32 ability, u32 viewTick, f32 origin[3], f32 dir[3], u16 hint` |
| `CastEvent` | 41 | Control, caster + observers | `u16 caster, u32 ability, u8 phase (start, complete, interrupt, rejected), f32 duration, u16 target, f32 point[3], u32 seq (owner only), str reason (≤128)` |
| `CombatEvents` | 42 | Control, AOI, batched per tick | `u8 n (≤64), n × {u16 source, u16 target, u32 what, u8 kind (hit, crit, blocked, dodged, immune, heal, heal crit, absorbed), f32 amount}` |
| `ProjectileSpawn` | 43 | Control, AOI | `u32 id, u16 owner, u32 ability, f32 origin[3], f32 velocity[3], f32 gravity, f32 maxDistance` |
| `ProjectileEnd` | 44 | Control, AOI | `u32 id, f32 position[3], u16 hit` |
| `StatusUpdate` | 45 | Control, owner + AOI | `u16 entity, u8 n (≤32), n × {u32 status, u8 stacks, f32 remaining, f32 duration}` (the whole set, on change) |
| `CharacterState` | 46 | Control, owner | `u32 class, u32 spec (the deepest tier chosen; v21), u8 level, u32 xp, u32 xpToNext, u8 flags (needs class, can specialize, dev commands, no aggro, can respec (v21)), u8 n, n × u32 ability, u8 nc, nc × {u32 ability, f32 remaining, f32 total}, f32 globalCooldown`; v21 appends `u8 nt (≤64), nt × {u32 talent, u8 rank (≥1)}, u8 resets in the window` |

`CastEvent` start carries the cast or channel time; complete carries the cooldown that started
(for ground AoEs, the landing delay so observers can draw the telegraph). Combat events go to
anyone who can see either side.

### Dungeon messages (v7, Stage 5)

See DUNGEONS.md. Actions 46 `LeaveInstance` and 47 `JoinInstance` (Dev; strs: a player name) are new.

| Type | Id | Channel | Payload |
|---|---|---|---|
| `RealmChange` | 50 | Control **and** Stream, owner | `u32 realm, u32 tick, u8 kind (overworld, dungeon), str dungeonId (≤64; empty only for the overworld), u64 seed, f32 spawn[3], str name (≤96)` |
| `PortalGroup` | 51 | Control, members | `str dungeonId, str name, f32 countdown (< 0 = you left the group), u8 members, u8 maxMembers, u8 flags` (v23: 1 Heroic, 2 you may choose Heroic) |
| `EncounterState` | 52 | Control, realm | `u16 boss, u8 phase (0 = not pulled, ≤16), u8 flags (sealed, cleared), str name` |
| `CreatureYell` | 53 | Control, realm | `u16 creature, str text (≤160)` |
| `DebugPath` | 54 | Control, observers (Dev servers with `--debug-paths`) | `u16 creature, u8 n (≤48), n × f32 point[3]` |

**RealmChange ordering:**
- `RealmChange` goes out on both reliable channels that carry world traffic.
- When the first copy arrives, the client rebuilds its world: an overworld from the seed, or the
  dungeon layout from `(dungeonId, seed)`.
- Until the second copy arrives, it drops world / entity messages still arriving on the other
  channel.
- It ignores snapshots older than `tick` (`RealmGate`, NETCODE.md).

### Social and economy messages (v8, Stage 6A)

See SOCIAL.md. `CharacterState` (46) gains a trailing `u64 gold`.

**New actions:**
- parties: 50 `PartyInvite`, 51 `PartyRespond`, 52 `PartyLeave`, 53 `PartyKick`, 54 `PartyPromote`;
- trade: 60 `TradeRequest`, 61 `TradeRespond`, 62 `TradeOffer` (ints: gold, then (bag slot, count) pairs, count 0 = the whole stack; v9), 63
  `TradeAccept`, 64 `TradeCancel`;
- vendors: 70 `VendorOpen`, 71 `VendorBuy` (vendor, stock index, count, the price seen: v20
  checks it for a pawn shop's resale stock, listed after its own), 72 `VendorSell`, 73 `VendorBuyback`;
- duels: 80 `DuelRequest`, 81 `DuelRespond`, 82 `DuelForfeit`.

`JoinInstance` (47) now works for party members on any server.

| Type | Id | Channel | Payload |
|---|---|---|---|
| `ChatSend` | 60 | C→S | `u8 channel (say, party, whisper, world, company (5, v19); never system), str target (whisper), str text (≤400; the server cleans and cuts it to 200)` |
| `ChatMessage` | 61 | Control | `u8 channel (+ system), str from, str to (whisper recipient), u16 fromEntity, str text (≤512), str tag (≤4, the sender's company tag, v19)` |
| `PartyState` | 62 | Control, members | `u32 partyId (0 = none), u8 n (≤5), n × {str name, u16 entity, u8 flags (online, leader, inDungeon), u8 level, u32 class, u8 health}`; exactly one leader |
| `PartyInvite` | 63 | Control, invitee | `str from` |
| `TradeState` | 64 | Control, both traders | `u8 phase (closed, incoming, outgoing, open), str partner, side mine, side theirs, str message (≤128)`; side = `u64 gold, u8 n (≤8), n × slot content, u8 m, m × {u8 bag slot, u16 count (0 = all)} (yours only; the count since v9), u8 accepted` |
| `VendorStock` | 65 | Control, shopper | `u16 vendor (0 = window closed), str name, u8 n (≤48), n × {slot content, u32 price, i32 stock (-1 = unlimited), str locked (≤96, v18: why this player can't buy it, "" = can)}, u8 b (≤10), b × {slot content, u32 price}, u8 c (≤16), c × str category, f32 sellRate (0..1), f32 repairRate (0..10, 0 = doesn't repair; v16), u8 discount (percent, 0..50; v18), u8 p (≤16), p × str trade kind, f32 preferRate (0..1; v20), f32 bulkRate (0..1, 0 = no bulk terms), u16 bulkPer (≤1000), f32 bulkStep (0..1), f32 bulkMost (0..1; v20, the wholesaler), u8 payBonus (percent of value added to what it pays for this player's standing, 0..50; v20, the Artificer)`. Prices are this player's, after the standing discount ([FACTIONS.md](FACTIONS.md#what-reputation-unlocks)) |
| `DuelState` | 66 | Control, duellists | `u8 phase (none, incoming, outgoing, countdown, active), str opponent, u16 opponentEntity, f32 centre[3], f32 radius, f32 timeLeft` |
| `WorldTime` | 67 | Control, everyone (v12) | `f32 hour (0..24), f32 dayMinutes (real minutes per day, 0 = stopped)`: on joining and when the clock jumps; clients run the clock between ([TOWNS.md](TOWNS.md#day-and-night)) |

Slot contents use the `InventoryUpdate` encoding (`writeSlotContent`).

### Quest messages (v15)

See [QUESTS.md](QUESTS.md). Both sides load the same quest files, so messages carry quest ids
and progress only. New actions: 25 `Talk`, 26 `UseItem` (above); 100 `QuestAccept`,
101 `QuestComplete`, 102 `QuestAbandon` (strs: quest id; v18: `QuestComplete` may add an int, the
`choose_one` reward picked, from 0). Accepting and handing in only work
from the last `QuestOffer` the server sent, while its giver is still in reach.

| Type | Id | Channel | Payload |
|---|---|---|---|
| `QuestLogState` | 70 | Control, owner | `u8 n (≤20), n × {str id (≤64), u8 m (≤16), m × u16 progress, u32 seconds left (≤86400, 0 = untimed; v18)}, u16 d (≤4096), d × str id, u16 h (≤1024), h × str rumor id` (the rumors, v18): the whole log, on joining and whenever it changes (collect objectives: the client counts its own bag) |
| `MapState` | 73 | Control, owner | `u8 full, u16 n (≤8192), n × {i16 x, i16 z}, u16 m (≤512), m × {i32 regionX, i32 regionZ}, u8 hasBind, [f32 x, f32 z, str name (≤64)]` (v17): explored map cells and visited towns, all of them (`full`, maybe over several messages) or the new ones; the bind point ([WORLD_MAP_AND_TRAVEL.md](WORLD_MAP_AND_TRAVEL.md#exploration)) |
| `QuestOffer` | 71 | Control, owner | `u8 source (npc, creature, block, item), u16 entity, i32 cell[3], i32 slot (-1..), str name (≤64), u8 shop, u8 bind (v17), str boundTo (≤64; only with bind), u8 caravan (v17), u8 heals (v18), [u16 healReadyIn (seconds; only with heals)], u8 artificer (v18), u8 n (≤16), n × {str quest, u8 state (offer, turn in, in progress)}`; no entries, no shop, no bind, no caravan, no heals and no artificer = close the dialog |
| `RecipeState` | 76 | Control, owner | `u8 full, u16 n (≤1024), n × str recipe (≤64)` (v17): recipes learned from scrolls, all at join (`full`), then each newly learned one ([SKILLS.md](SKILLS.md#known-recipes)) |
| `RepState` | 77 | Control, owner | `u8 full, u16 n (≤256), n × {str faction (≤64), i32 standing}` (v18): standing with each faction, every non-zero one at join (`full`), then the changed ones ([FACTIONS.md](FACTIONS.md#reputation)) |
| `FriendsState` | 79 | Control, owner | `u8 n (≤100), n × {str name (≤32), u8 online, u8 level (0 when offline)}, u8 m (≤100), m × str name` (v19): your friends and ignore list, whole, at join and after any change, including a friend logging in or out ([SOCIAL.md](SOCIAL.md#friends-and-ignore)) |
| `MailSend` | 81 | Control, C->S | `u32 requestId, str to (≤32), str subject (≤60), str body (≤500), u32 gold, u8 n (≤6), n × {u8 bag slot, u32 count (0 = the whole stack)}` (v19): send a letter; answered by an `ActionResult` with that id ([SOCIAL.md](SOCIAL.md#mail)) |
| `CompanyState` | 83 | Control, owner | `u32 id (0 = none), str name (≤24), str tag (≤4), u8 your rank (0 Leader, 1 Officer, 2 Member, 3 Initiate), u16 n (≤500; 0 when id is 0), n × {str name, u8 rank, u8 online, u8 level (0 offline), u32 days since joining, str note (≤60)}, u16 registrar (the npc whose charter form is open, 0 = none), u32 charter cost, str motd (≤200; "" when id is 0), u32 purse gold, str hall (≤80, its name; ""), u16 days until rent, u32 rent due, u16 clerk (the Hall Clerk whose ledger is open, 0 = none), u8 hall status (0 to let, 1 yours, 2 another company's), str hall name (≤80), str tenant (≤24), u32 down payment, u32 rent, u16 rent period in days}` (v19; no purse or hall when id is 0): your company, at login and on each change ([SOCIAL.md](SOCIAL.md#companies)) |
| `CompanyInvite` | 84 | Control, owner | `str from, str company, str tag` (v19): an invite into a company; answer with `CompanyRespond` within 60 s |
| `MarketState` | 86 | Control, shopper | `u16 broker (0 = window closed), u8 view (0 yours, 1 a search), str query (≤64), u16 page, u32 total matches, u8 n (≤50), n × {u32 id, slot content, u32 price for the lot (≥1), str seller (≤32), u32 seconds left, u8 mine, str where (≤64; a stall's goods: "Stall 2, Ashford", bought there)}, u8 yours, u8 max listings, f32 feePerDay (0..1), f32 cut (0..1), u32 feeMin, u8 d (≤8), d × u8 days, u8 defaultDays, u8 sort (0..2), str history item (≤64), u8 h (≤10), h × {u32 price for the lot, u32 count (≥1), u32 seconds ago}` (v20): the market at the Broker you have open ([SOCIAL.md](SOCIAL.md#the-market)) |
| `BazaarState` | 87 | Control, at a Bazaar | `u16 npc (0 = window closed), u8 kind (0 a Steward, 1 a stall merchant), str town (≤64), u32 rent a day, u8 max days, u8 slots (≤24), f32 cut (0..1), u8 n (≤32), n × {u8 number (≥1), str renter (≤32; "" free), u32 seconds of rent left, u8 goods, u8 mine}, u8 focus (the stall whose goods follow; 0 none), u8 g (≤24; none without a focus), g × {u32 listing id, slot content, u32 price for the lot (≥1)}, str your stall (≤96; "" none), u32 its seconds left` (v20): a Steward shows its town's stalls and your own goods there; a stall merchant its stall ([SOCIAL.md](SOCIAL.md#bazaar-stalls)) |
| `StallShow` | 88 | Control, near a Bazaar | `u8 n (≤32), n × {i32 x, i32 y, i32 z (the stall merchant's anchor cell), str renter (1..32), u8 g (≤24), g × slot content}` (v20): the rented stalls within 160 m, for their signs and counters; sent when it changes ([SOCIAL.md](SOCIAL.md#bazaar-stalls)) |
| `ConsignState` | 89 | Control, at a Consigner | `u16 npc (0 = window closed), str town (≤64), f32 cut (0..1), u8 days, u8 max things each, u16 page, u32 total, u8 n (≤50), n × market row (as in `MarketState`), u8 m (≤50), m × market row (yours here)` (v20): everything left with this town's Consigner, cheapest each first, and your own goods there ([SOCIAL.md](SOCIAL.md#consignment)) |
| `CompanyVault` | 85 | Control, owner | `u8 open, u8 tabs (1-4; 0 closed), u16 n, n × {u16 index, slot}, u32 purse gold, i32 gold you may still take today (-1 no limit), i32 things you may still take (-1), u8 m (≤50), m × {u32 seconds ago, str text (≤120)}` (v19): the company vault you have open, newest log line first; `open` 0 closes the window ([SOCIAL.md](SOCIAL.md#the-company-vault)) |
| `MailState` | 82 | Control, owner | `u8 n (≤50), n × {u32 id (≥1), str from (≤32, "" = system), str subject, str body, u32 gold (≤100 000), u8 ni (≤6), ni × slot content (not empty), u8 flags (1 read, 2 returned), u32 seconds left}` (v19): your mailbox, newest first, at login and on each change |
| `WhoList` | 80 | Control, owner | `u16 total (≥ n), u8 n (≤50), n × {str name (≤32), u8 level (≥1), str class (≤32, "" = none), str where (≤64), str tag (≤4)}` (v19): the answer to `WhoQuery`, by name ([SOCIAL.md](SOCIAL.md#who)) |
| `DialogueState` | 78 | Control, owner | `u16 npc entity, str speaker (≤64), str text (≤1024), u8 n (≤12), n × {u8 index (<12), str answer (1..200)}` (v18): an NPC's line and the answers that hold; entity 0 closes the window ([DIALOGUE.md](DIALOGUE.md)) |
| `SkillState` | 75 | Control, owner | `u8 full, u8 n (≤64), n × {str skill (≤64), u32 xp}` (v17): total XP per skill, every skill with XP at join (`full`), then the changed ones ([SKILLS.md](SKILLS.md)) |
| `CaravanState` | 74 | Control, owner | `u16 master (0 = window closed, then n = 0), str from (≤64), u16 n (≤512), n × {i32 regionX, i32 regionZ, str name (≤64), u32 fee, u32 metres}` (v17): the towns this character has visited, nearest first, with the fare from here ([WORLD_MAP_AND_TRAVEL.md](WORLD_MAP_AND_TRAVEL.md#caravans)) |

### Bank messages (v16)

The personal bank (Stage 9; [ITEMS_AND_CRAFTING.md](ITEMS_AND_CRAFTING.md#bank)). Bank slot
refs are `kBankBase` (1000) + index. Every bank action except `BankOpen` needs the window open.

| Action | Id | Ints |
|---|---|---|
| BankOpen | 110 | banker entity (`VendorOpen` / `Talk` on a banker does the same) |
| BankMove | 111 | from ref, to ref, count (0 = all): bag ↔ bank or within the bank; splits, merges and swaps like `Move` |
| BankBuyTab | 112 | — (the next tab, for `game.json` `bank.tab_prices`) |
| BankClose | 113 | — |
| BankDeposit | 114 | bag slot: tops up bank stacks of the same kind, then the first empty bank slot |
| CaravanOpen | 120 | Caravan Master entity: the travel window (`CaravanState`; v17) |
| CaravanTravel | 121 | town region x, z: a visited town; pays the fare and goes there (v17) |
| CaravanClose | 122 | — (v17) |
| SetSkill | 123 | Dev: ints: level; strs: skill id (`""` = every skill) (v17; [SKILLS.md](SKILLS.md#requirements)) |
| PriestHeal | 125 | priest entity (its creature `heals`): full health and mana, harmful statuses lifted, once per `priests.cooldown_seconds` (v18; [FACTIONS.md](FACTIONS.md#priests)) |
| DialogueChoose | 126 | npc entity, choice index (from `DialogueState`): say that answer; refused if it isn't on the node or its condition no longer holds (v18; [DIALOGUE.md](DIALOGUE.md)) |
| Commission | 127 | Artificer entity (its creature `artificer`), `EquipSlot`, focus, second focus (-1 = none), and optionally a set (an index into the item database's sets; -1 or absent = none; Stage 14): one voucher, or the set's seal, for a piece of rolled gear at the player's level (v18; [ITEMS_AND_CRAFTING.md](ITEMS_AND_CRAFTING.md#rolled-gear)) |
| FriendAdd, FriendRemove, IgnoreAdd, IgnoreRemove | 128-131 | strs: a player's name, online or not (v19; [SOCIAL.md](SOCIAL.md#friends-and-ignore)) |
| CompanyMotd | 147 | strs: the message of the day in up to four 64-byte pieces, joined in order (≤200 bytes; none clears it; the rank table's `motd`) (v19) |
| CompanyDeposit | 148 | ints: gold: from your gold into the company purse (any member) (v19) |
| CompanyLease | 149 | ints: the Hall Clerk whose ledger is open: lease its hall for `companies.hall_down` from the purse (the rank table's `hall`) (v19) |
| CompanyRelease | 150 | give up the company's hall (the rank table's `hall`) (v19) |
| CompanyVaultOpen | 152 | ints: x, y, z: a `company_vault` block in your company's hall (v19) |
| CompanyVaultMove | 153 | ints: from ref, to ref, count (0 = all): a bag slot (0-35) or a vault slot (3000 + index); out of the vault counts against the rank table's `withdraw_items` (v19) |
| CompanyWithdraw | 154 | ints: gold: from the purse at the open vault (the rank table's `withdraw_gold` a day) (v19) |
| CompanyVaultClose | 155 | (v19) |
| DevGold | 156 | Dev: ints: gold (1..1,000,000) added to your purse; refused without Dev commands (v19; the Stage 12 play test) |
| MarketOpen | 157 | ints: a Broker's entity id within 5 m: the market window, showing your listings (v20; [SOCIAL.md](SOCIAL.md#the-market)) |
| MarketSearch | 158 | ints: Broker, page (from 0), sort (0 cheapest each, 1 newest, 2 ending soonest), slot (-1 any, else an `EquipSlot` 1-8), tier low, tier high (0 = any; 0..99), price low, price high (0 = any); strs: part of an item's name (≤64; "" = everything), trade category (≤32), trade kind (≤32); draws on the search allowance (milestone 13) (v20) |
| MarketList | 159 | ints: Broker, bag slot, count (0 = the whole stack), price for the lot, days (one of `market.days`); pays the fee; draws on the listing allowance (milestone 13) (v20) |
| MarketCancel | 160 | ints: Broker, listing id: back to your bag, or by mail; the fee isn't refunded (v20) |
| MarketBuy | 161 | ints: Broker, listing id, the price you saw: to your bag, or by mail; "Already sold" when someone was first (v20) |
| MarketClose | 162 | (v20) |
| MarketPrices | 163 | ints: Broker, bag slot: the newest sales of what it holds, in the next `MarketState`; draws on the search allowance (milestone 13) (v20) |
| BazaarOpen | 164 | ints: a Bazaar Steward or stall merchant (v20; `VendorOpen` on one does the same) |
| StallRent | 165 | ints: Steward, stall number (from 1), days (1..`stall_max_days`) (v20) |
| StallRenew | 166 | ints: Steward, days (paid at most `stall_max_days` ahead) (v20) |
| StallGiveUp | 167 | ints: Steward: the stall's goods come back by mail; no refund (v20) |
| StallStock | 168 | ints: Steward or your stall's merchant, bag slot, count (0 = all), price for the lot; draws on the listing allowance (milestone 13) (v20) |
| StallTake | 169 | ints: Steward or your stall's merchant, listing id: back to the bag, or by mail (v20) |
| StallBuy | 170 | ints: stall merchant, listing id, the price seen (v20) |
| BazaarClose | 171 | (v20) |
| ConsignOpen | 172 | ints: a Consigner, page (v20; `VendorOpen` on one does the same, page 0) |
| ConsignLeave | 173 | ints: Consigner, bag slot, count (0 = all), price for the lot: no fee; at most `consign_max` per character per town; draws on the listing allowance (milestone 13) (v20) |
| ConsignTake | 174 | ints: Consigner, listing id: one of yours left with this town's Consigner, back to the bag or by mail (v20) |
| ConsignBuy | 175 | ints: Consigner, listing id, the price seen (v20) |
| ConsignClose | 176 | (v20) |
| DevEconomy | 178 | Dev: answers with gold made and sunk since the start, then this hour, the last hour and the online purses as system chat (`/economy`); refused without Dev commands (v20; [SOCIAL.md](SOCIAL.md#gold-in-and-out)) |
| DevMarketTick | 177 | Dev: the NPC market runs once now (`/market tick`); refused without Dev commands or with an empty basket (v20; [SOCIAL.md](SOCIAL.md#the-npc-market)) |
| CompanyPromote, CompanyDemote, CompanyLead, CompanyNote | 143-146 | strs: a name (and for Note the text, ≤60). One rank up or down for a lower rank, within the rank table; the Leader hands on leadership; your own note or a lower rank's (v19; [SOCIAL.md](SOCIAL.md#ranks-and-permissions)) |
| CompanyCharter, CompanyInvite, CompanyRespond, CompanyLeave, CompanyKick, CompanyDisband | 137-142 | Charter: ints: the registrar, strs: name, tag (after the dialogue's "charter" answer, within 8 m, for the fee). Invite / Kick: strs: a name (Officer and up; kick a lower rank). Respond: ints: 1 join, 0 decline. Leave. Disband (the Leader) (v19; [SOCIAL.md](SOCIAL.md#companies)) |
| MailTake, MailRead, MailDelete, MailReturn | 133-136 | ints: a letter's id. Take everything it carries (or nothing), mark it read, delete it (only once it carries nothing), send it back to its sender (v19; [SOCIAL.md](SOCIAL.md#mail)) |
| WhoQuery | 132 | strs: part of a name, a class id, a company tag (each "" = any); ints: lowest and highest level (0 = any). Answered with `WhoList`; one a second (v19; [SOCIAL.md](SOCIAL.md#who)) |
| SetReputation | 124 | Dev: ints: standing; strs: faction id (`""` = every faction with reputation) (v18; [FACTIONS.md](FACTIONS.md#reputation)) |

| Type | Id | Channel | Payload |
|---|---|---|---|
| `BankState` | 72 | Control, owner | `u16 banker (0 = window closed), u8 tabs, u8 maxTabs (≤4), u32 nextTabPrice (0 = none left), u16 n (≤ tabs × 36), n × {u16 index, slot content}`: the whole bank, on opening and after every change |

## Encryption

Since v29 (Stage 16, [ADR-0031](decisions/ADR-0031-encrypted-game-session.md)) every packet after
the key exchange is sealed. Code: `bq/net/Crypto.h` over Monocypher.

- **Exchange:** the client's one-use X25519 key; the server's one-use key, its identity key and an
  EdDSA signature over `"BlockQuest key exchange 1" + u32 version + client key + server key +
  identity`. Only the two exchange messages and a `ServerReject` before them go in the clear.
- **Keys:** BLAKE2b keyed with the shared secret over both one-use keys gives 64 bytes: the first 32
  seal client to server, the rest server to client.
- **Sealed packet:** `u64 counter` (per channel and direction, from 1), a 16-byte Poly1305 tag,
  then the XChaCha20 ciphertext of the message. The nonce is the counter and the channel byte.
  24 bytes more than the message.
- **Dropped, never acted on:** a packet that fails its tag, comes on another channel, repeats a
  counter, or is more than 1024 behind the newest on its channel.
- **Trust:** the server's identity key lives in its data folder (`server_identity.key`). The client
  remembers each `host:port`'s key the first time (`cache/client/identity/known_servers.txt`) and
  refuses a changed one with `UntrustedServer`. Tests and bots accept any key; the signature is
  always checked.

## Handshake flow

```
client                                  server
  | ENet connect ----------------------> |  peer tracked as "pending"
  | ClientKeyExchange (plain) ----------> |  check version, make keys, sign
  | <----------------- ServerKeyExchange (plain)  => sealed from here, both ways
  |   check the signature and the key (known_servers.txt)
  | ClientHello ------------------------> |  check content hash, capacity
  |   (--auth master: held for the token check, then the character lobby:
  |    CharacterList / Create / Delete / Select, until a character is selected)
  | <------------------------ ServerWelcome  (ids, spawn, seed, AOI, stream radius)   => active
  |            or ServerReject + ENet disconnect(reason)
  | <-- EntitySpawn... / ColumnInfo... / Snapshot (20 Hz)
  | InputBatch (20 Hz) ----------------> |
  ...
  | ENet disconnect(ClientQuit) --------> |  "client N disconnected: ClientQuit"
```

- Pending peers that send no hello within 5 s get rejected with `Timeout`.
- The host allocates `maxPlayers + 4` ENet slots, so a full server can still answer `ServerFull`.
- Every disconnect carries a `DisconnectReason` in ENet's 32-bit disconnect data. Data `0` means an
  ENet timeout.

## Disconnect reasons

`ClientQuit (1)`, `VersionMismatch (2)`, `ContentMismatch (3)`, `ServerFull (4)`, `Timeout (5)`,
`ServerShutdown (6)`, `BadMessage (7)`, `NameTaken (8)`, `AlreadyOnline (9)`, `AuthFailed (10)`,
`TokenExpired (11)`, `UntrustedServer (12)` (v29: the client refused the server's key),
`CharacterLimit (13)` (v30: a new character would pass the server's characters per account).

## Versioning

Bump `kProtocolVersion` (`Protocol.h`) on any wire change. Content agreement is separate: the
`contentHash` over `assets:/data/**` and `assets:/stamps/**` must match exactly.

## Tests

| File | Covers |
|---|---|
| `test_net.cpp` | handshake over real ENet: happy path, version mismatch, content mismatch, server full, shutdown |
| `test_login.cpp` | v30 Master Server logins through a fake Master Server: a good token in; no token, a forged, expired or banned one and a service that's down or slow refused with a reason; characters owned by the player, another player's or a second login refused, the characters-per-account limit, and a key file refused a player's character after a restart in key mode |
| `test_crypto.cpp` | v29 encryption: signatures, the identity key file, sealing (tampered, replayed, late, wrong channel, wrong direction, another session), known servers, an encrypted loopback session, a refused server key, an older client's plain hello answered with `VersionMismatch` |
| `test_messages.cpp` | round trips of every message, quantisation precision, incremental snapshot building, rejection of truncated or garbage packets |
| `test_server_loopback.cpp` | a real `GameServer` plus 16 bots over ENet for 8 s |
| `test_item_messages.cpp` | round trips of every v4 message, appearance built from an inventory, malformed packets rejected |
| `test_gameplay_loopback.cpp` | two bots over ENet: craft, equip and affix; stats, appearance and glow replicate; bad requests change nothing |
| `test_gather.cpp` | gathering over ENet: depletion, `BlockUpdate` to both clients, regrow, tool rules, chests, gates (open, close, close by themselves, not on a player), props |
| `test_combat_loopback.cpp` | creatures, telegraphs, blocking, death and respawn; classes, abilities, cooldowns, soft lock, XP, specializations, channels, heals, saving |
| `test_action_bar.cpp` | `ActionBarState` round trip and malformed packets; edits validated by the server; the bar restored on reconnect and after a server restart |
| `test_dungeon_messages.cpp` | v7 round trips and malformed packets; the realm gate's ordering rules |
| `test_dungeon_loopback.cpp` | portal groups, realm isolation, leaving, the boss encounter, creature AI over ENet |
| `test_persistence_loopback.cpp` | names claimed by key (`NameTaken`, `AlreadyOnline`); progress over a server restart |
| `test_social_loopback.cpp` | v8 round trips and malformed packets, chat cleaning; chat, parties, trades, merchants and duels over ENet |
| `test_quests.cpp`, `test_quest_loopback.cpp` | v15 round trips and malformed packets; talking, accepting, progress, handing in, reading an item and abandoning over ENet |
| `test_durability.cpp` | gear durability on the wire and `repairRate` round trips; wear on death, breaking and repairs over ENet |
| `test_map.cpp` | v17 `MapState` round trip and refusals; cells, a town discovered and the bind point arriving over ENet, and after a restart |
| `test_shared_nodes.cpp` | shared harvest nodes over ENet: once per player, running out (`BlockUpdate` to both), regrowing, and a node's lifetime over a restart |
| `test_skills.cpp` | v17 `SkillState` round trip and refusals; XP from a harvest, refining and a part, a level-up and a restart; requirements refusing, `SetSkill`, perks; `RecipeState`, a recipe refused until a scroll teaches it, and kept over a restart; add-ins (`Refine` strs after the recipe id) and their variant used up, over ENet |
| `test_travel.cpp` | v17 `CaravanState` round trip and refusals, `QuestOffer` caravan flag; a Caravan Master listing visited towns, refusing others, charging the fare and taking the player there, over ENet |
| `test_bind.cpp` | v17 `QuestOffer` bind fields; binding at a priest, respawning at the bind point and the bind point over a restart, over ENet |
| `test_bank.cpp` | v16 round trip and a slot past the tabs refused; opening, deposits, withdrawals, tab purchases and closing over ENet; the bank over a server restart |

## Version history

| Version | Stage | Change |
|---|---|---|
| 1 | 0 | initial handshake |
| 2 | 1 | the content hash also covers `assets:/stamps` (and `data/worldgen`), since both shape the generated world |
| 3 | 2 | game messages (input, snapshots, entity lifecycle, chunk stream, corrections). The handshake carries the stream radius, a debug spawn, the entity id and spawn, the AOI radius and fly permission |
| 4 | 3 | gameplay messages 20–28: actions and results, inventory state and deltas, stats, gather progress, block updates, entity appearance, server messages |
| 5 | 3 (play tests) | action bar: `ActionBarState` (29), `SetBarSlot` / `SwapBarSlots` actions (30, 31); ADR-0015 |
| 6 | 4 | combat: entity health and state in snapshots and spawns, creatures, own vitals and dodge state, block / dodge buttons, messages 40-46, actions 40-45, ability bar entries |
| 7 | 5 | dungeons: realms (`RealmChange` on two channels), portal groups, encounter state, yells, debug paths (messages 50-54), actions 46-47 |
| 8 | 6A | account keys in the hello and `NameTaken` / `AlreadyOnline`; chat, parties, trade, vendors, duels (messages 60-66, actions 50-82); gold in `CharacterState` |
| 9 | 6B | trades offer part of a stack: (slot, count) pairs in `TradeOffer`, a count per slot in `TradeState`; actions may carry 24 ints |
| 10 | water | `breath` and `maxBreath` at the end of `SelfVitals` (the snapshot header grows by 2 bytes) |
| 12 | towns | `WorldTime` (67): the day and night clock |
| 13 | auto-climb | `kEntityAutoClimb` (entity flags 1 << 7): a climb started by walking into a low wall ([CLIMBING.md](CLIMBING.md#auto-climb-low-walls)) |
| 15 | quests | `QuestLogState` (70), `QuestOffer` (71); actions `Talk` (25), `UseItem` (26), `QuestAccept` / `QuestComplete` / `QuestAbandon` (100-102) ([QUESTS.md](QUESTS.md)) |
| 16 | 9 | the personal bank: `BankState` (72); actions `BankOpen` / `BankMove` / `BankBuyTab` / `BankClose` / `BankDeposit` (110-114). Gear durability: a `u8` (0-100) at the end of gear slot contents; `f32 repairRate` at the end of `VendorStock`; action `VendorRepair` (74: vendor, gear ref or -1 for all) |
| 17 | 10 | bind points: `QuestOffer` gains `bind` and `boundTo`; action `Bind` (27). Exploration: `MapState` (73). Caravans: `QuestOffer` gains `caravan`, `CaravanState` (74), actions `CaravanOpen` / `CaravanTravel` / `CaravanClose` (120–122). Skills: `SkillState` (75), dev action `SetSkill` (123). Known recipes: `RecipeState` (76) |
| 18 | 11 | reputation: `RepState` (77), dev action `SetReputation` (124). What it unlocks: `VendorStock` gains `locked` per item and `discount`. Priests: `QuestOffer` gains `heals` and `healReadyIn`, action `PriestHeal` (125). Dialogue: `DialogueState` (78), action `DialogueChoose` (126). Artificers: `QuestOffer` gains `artificer`, action `Commission` (127). Rumors: `QuestLogState` gains the rumors heard. Quest extensions: `QuestLogState` gains each quest's seconds left, `QuestComplete` an optional int (the `choose_one` pick) |
| 19 | 12 | friends and ignore: `FriendsState` (79), actions `FriendAdd`, `FriendRemove`, `IgnoreAdd`, `IgnoreRemove` (128-131). Who: `WhoList` (80), action `WhoQuery` (132). Mail: `MailSend` (81), `MailState` (82), actions `MailTake`, `MailRead`, `MailDelete`, `MailReturn` (133-136). Companies: `CompanyState` (83), `CompanyInvite` (84), `CompanyVault` (85), actions `CompanyCharter` .. `CompanyRelease` (137-150) and `CompanyVaultOpen` .. `CompanyVaultClose` (152-155); the `Company` chat channel and tags in `ChatMessage` and `EntityAppearance`; dev action `DevGold` (156) |
| 20 | 13 | the economy: `VendorStock` gains `prefers` and `preferRate`, the trade kinds a store pays more for, the wholesaler's bulk terms, and the Artificer's standing bonus ([SOCIAL.md](SOCIAL.md#merchants)); the market: `MarketState` (86), actions `MarketOpen` .. `MarketPrices` (157-163); Bazaar stalls: `BazaarState` (87), actions `BazaarOpen` .. `BazaarClose` (164-171) ([SOCIAL.md](SOCIAL.md#bazaar-stalls)); stalls in the world: `StallShow` (88), and `MarketState` rows gain `where`; consignment: `ConsignState` (89), actions `ConsignOpen` .. `ConsignClose` (172-176) ([SOCIAL.md](SOCIAL.md#consignment)); the NPC market: dev action `DevMarketTick` (177) ([SOCIAL.md](SOCIAL.md#the-npc-market)); gold in and out: dev action `DevEconomy` (178) ([SOCIAL.md](SOCIAL.md#gold-in-and-out)); `MarketState` gains the order and recent prices ([SOCIAL.md](SOCIAL.md#the-market)) |
| 21 | 14 | classes (in progress): three tiers. `CharacterState.spec` is the deepest choice (a tier 2 Path, House, Guild or School, or a tier 3 specialization under it), and its can-specialize flag means the next tier is open; `ChooseSpec` takes a tier 2 under the class or a tier 3 under the chosen tier 2 ([CLASSES_AND_ABILITIES.md](CLASSES_AND_ABILITIES.md#tree)); talents: `CharacterState` gains the learned talents and the resets in the window and a can-respec flag, actions `TalentLearn` and `TalentReset` (179-180) ([CLASSES_AND_ABILITIES.md](CLASSES_AND_ABILITIES.md#talents)); hidden players: not spawned for players outside their party beyond 8 m, and an entity's `StatusUpdate` follows its `EntitySpawn` ([CLASSES_AND_ABILITIES.md](CLASSES_AND_ABILITIES.md#hidden)) |
| 22 | 14 | lootable corpses and chests: `LootState` (90), actions `LootCreature`, `LootTake`, `LootAll`, `LootClose` (181-184) |
| 23 | 15 | Heroic dungeons: `PortalGroup` gains a flags byte (1 Heroic, 2 you may choose Heroic), action `PortalMode` (185; ints: 1 Heroic, 0 normal) ([DUNGEONS.md](DUNGEONS.md#heroic)) |
| 24 | 15 | party loot: `PartyState` gains the loot mode (a byte after the members: 0 free for all, 1 Personal, 2 Group) and a member flag (8: the designated looter); `GroupLootState` (91): your open group loot boxes (id, title, seconds left, voters, and per item its id, contents, your vote and how many have voted); actions `PartyLootMode` (186; leader: ints: mode; strs: [the looter]) and `LootVote` (187; ints: box, item, vote: 1 Pass, 2 Greed, 3 Need) ([SOCIAL.md](SOCIAL.md#loot-modes)) |
| 25 | 15 | raids: `RaidState` (92), the `Raid` chat channel (6), `PartyInvite` gains a raid flag (byte), `PartyMember` flag 16 (raid assistant), actions `RaidForm` .. `RaidAssist` (188-193); ready checks: `ReadyCheckState` (93), actions `ReadyCheck` and `ReadyAnswer` (194-195); target markers: `MarkerState` (94), action `SetMarker` (196) ([SOCIAL.md](SOCIAL.md#raids)) |
| 26 | 15 | mounts: `EntityAppearance` gains `u32 mount` at the end (the riding status's id hash, 0 = on foot) ([ITEMS_AND_CRAFTING.md](ITEMS_AND_CRAFTING.md#mounts)) |
| 27 | 15 | fishing: `FishingState` (100: `u8 phase`, `f32` bobber x, y, z, tension, progress, time left, `u8 pulling`), actions `FishCast`, `FishHook`, `FishReel`, `FishStop` (197-200) ([SKILLS.md](SKILLS.md#fishing)) |
| 28 | 15 | achievements and titles: `AchievementState` (101: `u8 full`, `str title` (≤24), `u16 n`, n × {`str id`, `u32 progress`, `u64 completed` unix seconds}), action `SetTitle` (201, strs: the title or ""), `EntityAppearance` gains `str title` (≤24) after `mount` ([ACHIEVEMENTS.md](ACHIEVEMENTS.md)) |
| 34 | 16 | moderation: `ModCommand` (103, C→S: `u32 requestId`, `str line` ≤400), `ServerMessage` gains `u8 banner`, `ChatMessage` and `EntityAppearance` gain `u8 gm` at the end, `CharacterState` flags 32 (mod) and 64 (admin), disconnect reasons `Kicked` (14) and `Banned` (15) ([MODERATION.md](MODERATION.md)) |
| 36 | 17 | the view distance changed while playing: action `ViewDistance` (202; ints: chunk columns, clamped like `ClientHello.streamRadius`) ([SETTINGS.md](SETTINGS.md#view-distance)) |
| 37 | 17 | `ServerWelcome` ends its spawn with `f32 yaw`: a new character faces the innkeeper ([TOWNS.md](TOWNS.md#where-new-characters-start)) |
| 35 | 16 | disconnect reason `TooManyRequests` (16): an address connects or fails to sign in too often. It may come in a plain `ServerReject` before the key exchange ([MODERATION.md](MODERATION.md#limits)) |
| 33 | 16 | `CharacterClaim` (102: `str name`, the key file's 32 bytes), in the lobby: a key file's character moves to the signed-in player ([PERSISTENCE.md](PERSISTENCE.md#claiming-a-key-files-character)) |
| 32 | 16 | the create and select screens: `CharacterCreate` gains the starter class and the look (an encoded `EntityAppearance`, id 1), each `CharacterEntry` the character's look and gear the same way ([PERSISTENCE.md](PERSISTENCE.md#the-character-lobby)) |
| 31 | 16 | the character lobby: `CharacterList` (95), `CharacterSelect` (96), `CharacterCreate` (97), `CharacterDelete` (98) and `CharacterActionResult` (99, gains `u32 reason`) flow between the token check and the welcome ([PERSISTENCE.md](PERSISTENCE.md#the-character-lobby)) |
| 30 | 16 | Master Server logins: `ClientHello` gains `str sessionToken`; `CharacterLimit` (13). On `--auth master` servers the hello is held until the Master Server checks the token ([PERSISTENCE.md](PERSISTENCE.md#master-server-logins)) |
| 29 | 16 | the encrypted session: `ClientKeyExchange` (4) and `ServerKeyExchange` (5) before the hello, every later packet sealed, `UntrustedServer` (12) ([Encryption](#encryption), ADR-0031) |
