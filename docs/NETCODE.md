# Netcode: authority, prediction, replication, streaming

Stage 2. Byte layouts are in [NETWORK_PROTOCOL.md](NETWORK_PROTOCOL.md). Code lives in
`src/shared/bq/sim/` (Shared, so the dedicated server, the bot harness and the tests all run the same logic).

```
            client (60 Hz frames)                         server (20 Hz ticks, sim::GameServer)
  input --> Predictor.addCommand (apply now) --InputBatch 20 Hz--> PlayerSim queue
            render predictedPos + smoothing                 tick: apply queued cmds (budgeted)
            <-- Snapshot 20 Hz (own state @ lastInputSeq,   replicate: AOI + priority budget
                nearby entities) -- reconcile, interpolate  stream: ColumnInfo / ChunkData
```

## Server authority

- **The server owns positions.** `PlayerSim` applies each client's input commands with the same
  pure `stepCharacter` the client predicts with, against `ServerWorld` (the server's voxels).
- **Speed cap:** commands are applied against a **real-time budget**. Each tick earns
  `tick / (1/60 s)` commands, with a burst cap of 6 and a queue cap of 12, so flooding inputs cannot
  move a player faster than real time (tested).
- **Input limits:**
  - move vectors are clamped;
  - fly is honoured only if the server allows it (`--no-fly` / `--allow-fly`; allowed by default
    in Dev builds).
- **Held while loading:** a player whose terrain the server hasn't generated yet is held in place.
- **Silent clients:** a client that goes silent for 250 ms keeps falling under gravity (no hovering).
- **Falling out:** players that fall out of the world are respawned with a reliable
  `ServerCorrection`.

- **Sending input** (Stage 17): a client sends a batch every 3 commands, one for each server tick, and
  at once when a key goes down or up (`net::inputDue`), with its last 9. Each command travels three times, so two lost packets in a row lose nothing. A batch holds
  only what changed between commands, usually 15 bytes. At 30 a second the packets' own overhead
  (64 bytes) was most of the upstream. The price is about 13 ms before the server hears of a turn;
  keys don't wait, and neither does the player's own screen.

## Client prediction & reconciliation (`Prediction.h`)

1. Every 60 Hz command gets a sequence number, is applied locally at once, and is kept until
   acknowledged.
2. Each `Snapshot` carries the authoritative state after `lastInputSeq`. The predictor rewinds to
   it, drops acknowledged commands and **replays** the rest.
3. If the result differs from the prediction, the rendered position stays continuous and the offset
   **decays over ~100 ms**. Errors above 2 m snap.

The test (`test_prediction.cpp`) uses 100 ms RTT, ±15 ms jitter and 10% loss both ways over ramps
and partial steps. Result: 0 corrections, 0 m error, and no lost input.
The same holds with 100 ms each way and 2% loss, turning all the time (Stage 17).

## Remote players (`Interpolation.h`)

- **Timing:** the client estimates server time from snapshot ticks and renders remote players
  **100 ms behind** it (two ticks of jitter cover). Position is interpolated linearly and yaw by
  shortest arc.
- **Late data:** past the newest sample it extrapolates for at most 100 ms, then holds.
- **Gaps:** entities that stood still aren't re-sent every tick. When an update arrives after a
  gap, the previous sample is repeated one tick before it, so movement starts on time.
- **Avatars:** coloured instanced boxes (body, head and a facing nub) with ImGui name tags for the
  nearest 32 within 48 m.

## Area of interest & snapshots (`Replication.h`)

- **Grid:** a 32 m spatial grid, rebuilt each tick.
- **Interest radius:** a client knows entities within `aoi_radius` (128 m). They enter with a
  reliable `EntitySpawn` and leave with `EntityDespawn` only beyond 128 + 16 m (hysteresis).
  - **Statuses:** a `StatusUpdate` with what's on the entity follows its spawn (Stage 14), then
    one each time its set changes. Clients forget an entity's statuses when it despawns.
  - **Hidden players** (Stage 14) are sent to others only within 8 m (`hiddenRadius`), or to
    their own party at any distance ([CLASSES_AND_ABILITIES.md](CLASSES_AND_ABILITIES.md#hidden)).
- **Snapshot contents:** one unreliable `Snapshot` per tick carries the client's own state plus as
  many 14-byte entity updates as fit in **`snapshot_budget_bytes`** (1100).
  - **Order:** a per-(client, entity) priority accumulator grows by `1 + 24 / max(distance, 4)`
    every tick an entity has changed, so near players update every tick and far ones less often.
  - **Refresh:** unchanged entities are skipped except for a 1 Hz refresh.
- **Bounded cost:** per-client bandwidth is fixed by the budget whatever the crowd: no O(N²)
  blow-up. Tests check the budget holds with 127 players crowded around one client, and that every
  entity is still updated within 1 s (worst observed: 0.2 s).

## Hybrid, hash-verified chunk streaming (`ChunkStreamer.h`, ADR-0009)

The world is deterministic, so the server mostly tells clients *which* columns to build, and
proves they built the right thing:

| Column | Server sends | Client does |
|---|---|---|
| unmodified (version 0) | `ColumnInfo` "generate" token (14 B) | generates it from the seed |
| inside the simulation radius (2 columns; the server has it loaded) | `ColumnInfo` with 8 chunk hashes (78 B) | compares with its own hashes |
| any streamed column, spot audit (one per client per second) | hashes computed on a server worker | compares |
| edited (version > 0) | hashes + `ChunkData` for edited chunks | uses the server's chunks |
| hash mismatch | `ChunkData` after the client's `ChunkRequest` | replaces its chunk |
| beyond radius + 2 | `ColumnUnload` | drops it |

- **Quiet ticks** (Stage 17): once a client has every column and hash around it, nothing is searched for
  until it crosses into another column or the world is edited (`ServerWorld::edits`).
- **Pacing:** announcements are nearest-first, capped at `stream_budget_bytes` (4 KB) per client per
  tick, and paused while more than 96 KB of reliable data is unacknowledged.
- **Client side:** the client (`ClientWorld` network mode) generates and meshes only announced
  columns. Chunk data replaces the generated chunk and remeshes it and its neighbours.
- **Dev flags:**
  - `--test-edits` builds a marker pillar at spawn, so the data path runs in normal sessions;
  - `--stream-full` sends every chunk as data, as the worst-case measurement.

## Server world (`ServerWorld.h`)

- **What's loaded:** only the simulation radius (5 × 5 columns) around each player is generated on
  the server, on `JobSystem` workers.
- **Unloading:** columns unload 10 s after nobody needs them.
- **Edits:** `setVoxel` bumps the column version and pins the column in memory. Since Stage 6A the
  edited chunks are saved to region files and come back pinned after a restart (PERSISTENCE.md).

## Realms (Stage 5, ADR-0019)

- **What a realm is:** the overworld is realm 0. Every dungeon instance is another realm, with its
  own `ServerWorld`, `ChunkStreamer`, nav grid and creatures, inside the same `GameServer`.
- **Isolation:**
  - Replication builds one spatial grid per realm, so a player's view only finds entities of their
    own realm.
  - Combat and Lua refuse cross-realm pairs.
- **What the server does on a move:**
  1. Drops the player from the old realm's streamer and adds them to the new one.
  2. Gives them a fresh `ClientView` (it knows nothing yet).
  3. Resets their simulation at the new spawn.
  4. Sends `RealmChange` on **Control and Stream**, then a `ServerCorrection`.
- **Why two copies:** ENet orders each channel, but not one channel against another. When the
  first `RealmChange` copy arrives, the client:
  - rebuilds its world (the overworld from the seed, a dungeon from `(id, seed)`; see DUNGEONS.md);
  - clears its entities and prediction.

  Until the second copy arrives, its `RealmGate` drops old-realm traffic still arriving on the other
  channel:
  - on Stream: columns and block updates;
  - on Control: spawns, despawns, appearance, statuses, casts, combat events, projectiles,
    corrections, encounter messages.

  Everything else (inventory, chat, character state) always goes through. Unreliable snapshots
  from before the change's server tick are ignored.
- **Bots** use the same gate.

## Metrics

`GameServer` records one `ServerSecond` per second (columns and stream bytes summed over all realms):
- **tick time:** average, p99, max, and the sim / replication / stream split;
- **players and entities:** player count, average entities in view, stalest entity update;
- **traffic:** wire bytes and datagrams both ways, snapshot bytes, stream bytes;
- **world:** columns loaded and generating.

The server prints them every 10 s, writes `--stats-csv`, and prints a PASS/FAIL summary at exit
(see [LOAD_TESTING.md](LOAD_TESTING.md)). The client's F3 Debug window "Network" section shows:
- RTT, snapshot rate and bandwidth;
- players in view and avatars drawn;
- unacknowledged inputs, corrections and prediction error;
- columns announced, verified, mismatched and downloaded.
