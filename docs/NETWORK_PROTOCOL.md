# Network protocol (v3)

ENet over UDP, default port **27015**. Code: `src/shared/bq/net/`: the handshake in `Protocol.h`, and the in-session messages in `GameMessages.h`.
How the messages are used is in [NETCODE.md](NETCODE.md).

## Channels

| # | Name | Delivery | Use |
|---|---|---|---|
| 0 | Control | reliable, ordered | handshake, entity spawn/despawn, server corrections |
| 1 | State | unreliable **sequenced** (late packets dropped) | input batches (C→S), snapshots (S→C) |
| 2 | Stream | reliable, ordered | chunk streaming: column info, chunk data, unloads, requests |

## Packet format

Each packet is a `u8 MessageType` followed by a little-endian `BinaryWriter` payload. Decoders
reject wrong types, truncated packets, trailing bytes, out-of-range counts and non-finite floats.
A peer that sends an unknown message type after the handshake is disconnected with `BadMessage`.

### Handshake

| Type | Id | Direction | Payload |
|---|---|---|---|
| `ClientHello` | 1 | C→S | `u32 protocolVersion, u64 contentHash, str playerName (≤32), u8 streamRadius, u8 hasDebugSpawn, f32 spawnX, f32 spawnZ` |
| `ServerWelcome` | 2 | S→C | `u32 clientId, u32 tickRate, u64 serverTick, u64 worldSeed, str serverName, u16 entityId, f32 spawn[3], f32 aoiRadius, u8 streamRadius, u8 allowFly` |
| `ServerReject` | 3 | S→C | `u32 reason, str message` |

The server reads the protocol version first (`peekHelloVersion`), so a client with a different
hello layout still gets `VersionMismatch` rather than `BadMessage`. The debug spawn is honoured only
by servers started with `--allow-debug-spawn` (the bot harness and tests).

### In-session messages (v3)

| Type | Id | Channel | Payload | Size |
|---|---|---|---|---|
| `InputBatch` | 10 | State, C→S | `u32 firstSeq, u8 n (≤8), n × {i8 moveX, i8 moveY, u16 yaw, u8 buttons}` | 6 + 5n |
| `Snapshot` | 11 | State, S→C | `u32 serverTick, u32 lastInputSeq, f32 selfPos[3], f32 selfVel[3], u8 selfFlags, u16 n, n × EntityUpdate` | 36 + 12n |
| `EntitySpawn` | 12 | Control | `u16 id, u8 kind, str name, u32 colour (RGBA), f32 pos[3], u16 yaw` | ~30 |
| `EntityDespawn` | 13 | Control | `u16 id` | 3 |
| `ColumnInfo` | 14 | Stream | `i32 cx, i32 cz, u32 version, u8 hasHashes [, 8 × u64 chunk hash]` | 14 / 78 |
| `ChunkData` | 15 | Stream | a `BQCH` chunk blob (RLE, includes its coordinate) | ~30 B – 10 KB |
| `ColumnUnload` | 16 | Stream | `u16 n, n × {i32 cx, i32 cz}` | 3 + 8n |
| `ChunkRequest` | 17 | Stream, C→S | `i32 cx, i32 cy, i32 cz` | 13 |
| `ServerCorrection` | 18 | Control | `f32 pos[3], u32 inputSeq` | 17 |

**EntityUpdate (12 bytes):**

| Field | Encoding |
|---|---|
| `u16 id` | entity id |
| `i24 x`, `i24 z` | 1/32 m, range ±262 km |
| `i16 y` | 1/32 m, range ±1024 m |
| `u8 yaw` | 1/256 turn |
| `u8 flags` | onGround, flying, sprinting |

- **Absolute values:** positions are absolute rather than deltas, so a lost snapshot never corrupts later ones.
- **Exact own state:** the receiving player's own state uses exact `f32`s, because reconciliation replays from it.

**Input commands** are sampled at 60 Hz:
- `yaw` is `u16` (1/65536 turn);
- `moveX`/`moveY` run from −127 to 127;
- `buttons` are jump, sprint, flyUp, flyDown and fly.

`cmds[i]` has sequence number `firstSeq + i`. Each batch repeats the newest 6 commands, so up to two
consecutive lost batches lose no input.

**Chunk hash:** FNV-1a over the chunk's voxel bits in index order (`Chunk::contentHash`). It
depends only on content, not on the coordinate or the storage mode.

## Handshake flow

```
client                                  server
  | ENet connect ----------------------> |  peer tracked as "pending"
  | ClientHello ------------------------> |  check version, content hash, capacity
  | <------------------------ ServerWelcome  (ids, spawn, seed, AOI, stream radius)   => active
  |            or ServerReject + ENet disconnect(reason)
  | <-- EntitySpawn... / ColumnInfo... / Snapshot (20 Hz)
  | InputBatch (30 Hz) ----------------> |
  ...
  | ENet disconnect(ClientQuit) --------> |  "client N disconnected: ClientQuit"
```

- Pending peers that send no hello within 5 s get rejected with `Timeout`.
- The host allocates `maxPlayers + 4` ENet slots, so a full server can still answer `ServerFull`.
- Every disconnect carries a `DisconnectReason` in ENet's 32-bit disconnect data. Data `0` means an
  ENet timeout.

## Disconnect reasons

`ClientQuit (1)`, `VersionMismatch (2)`, `ContentMismatch (3)`, `ServerFull (4)`, `Timeout (5)`,
`ServerShutdown (6)`, `BadMessage (7)`.

## Versioning

Bump `kProtocolVersion` (`Protocol.h`) on any wire change. Content agreement is separate: the
`contentHash` over `assets:/data/**` and `assets:/stamps/**` must match exactly.

## Tests

| File | Covers |
|---|---|
| `test_net.cpp` | handshake over real ENet: happy path, version mismatch, content mismatch, server full, shutdown |
| `test_messages.cpp` | round trips of every message, quantisation precision, incremental snapshot building, rejection of truncated or garbage packets |
| `test_server_loopback.cpp` | a real `GameServer` plus 16 bots over ENet for 8 s |

## Version history

| Version | Stage | Change |
|---|---|---|
| 1 | 0 | initial handshake |
| 2 | 1 | the content hash also covers `assets:/stamps` (and `data/worldgen`), since both shape the generated world |
| 3 | 2 | game messages (input, snapshots, entity lifecycle, chunk stream, corrections). The handshake carries the stream radius, a debug spawn, the entity id and spawn, the AOI radius and fly permission |
