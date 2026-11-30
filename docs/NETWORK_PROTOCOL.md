# Network protocol (v1)

ENet over UDP, default port **27015**. Code: `src/shared/bq/net/`.

## Channels

| # | Name | Delivery | Use |
|---|---|---|---|
| 0 | Control | reliable | handshake, session control |
| 1 | State | unreliable sequenced | movement / snapshots (Stage 2) |
| 2 | Stream | reliable | chunk streaming (Stage 1/2) |

## Packet format

`u8 MessageType` followed by a `BinaryWriter` payload. Decoders reject wrong types, truncation, and
trailing bytes.

| Type | Id | Direction | Payload |
|---|---|---|---|
| `ClientHello` | 1 | C→S | `u32 protocolVersion, u64 contentHash, str playerName (≤32)` |
| `ServerWelcome` | 2 | S→C | `u32 clientId, u32 tickRate, u64 serverTick, u64 worldSeed, str serverName` |
| `ServerReject` | 3 | S→C | `u32 reason, str message` |

## Handshake

```
client                                  server
  | ENet connect ----------------------> |  peer tracked as "pending"
  | ClientHello ------------------------> |  check protocol version, content hash, capacity
  | <------------------------ ServerWelcome  (clientId, tick rate, tick, seed)   => active
  |            or ServerReject + ENet disconnect(reason)
  ...
  | ENet disconnect(ClientQuit) --------> |  "client N disconnected: ClientQuit"
```

- Pending peers that send no hello within 5 s get rejected with `Timeout`.
- The host allocates `maxPlayers + 4` ENet slots, so a full server can still answer `ServerFull`
  instead of silently dropping the connection.
- Every disconnect carries a `DisconnectReason` in ENet's 32-bit disconnect data. Data `0` means an
  ENet timeout.

## Disconnect reasons

`ClientQuit (1)`, `VersionMismatch (2)`, `ContentMismatch (3)`, `ServerFull (4)`, `Timeout (5)`,
`ServerShutdown (6)`, `BadMessage (7)`.

## Versioning

Bump `kProtocolVersion` (`Protocol.h`) on any wire change. Content agreement is separate: the
`contentHash` over `assets:/data/**` must match exactly.

## Tests

`src/tests/test_net.cpp` runs the real `ServerHost` and `ClientConnection` over 127.0.0.1:27115. It
covers the happy path with a clean `ClientQuit`, version mismatch, content mismatch, server full, and
graceful server shutdown.

## Version history

| Version | Stage | Change |
|---|---|---|
| 1 | 0 | initial handshake |
| 2 | 1 | the content hash also covers `assets:/stamps` (and `data/worldgen`), since both shape the generated world. The client adopts `ServerWelcome.worldSeed` and regenerates its local world. |
