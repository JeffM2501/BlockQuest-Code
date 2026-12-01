# ADR-0009: Hybrid, hash-verified chunk streaming

**Status:** accepted (Stage 2, 2026-11-30)

**Context.** The server must decide what world each client has (server authority, and edits from
Stage 3 onward), but the terrain is a deterministic function of seed and content (ADR-0006). There
were two options:

1. **Send every chunk as data.** This is the simplest authority model.
2. **Let clients generate.** Bandwidth is tiny, but the client must be trusted to build the right
   world.

Generating every client's whole view on the server just to hash it is also expensive. With 128
bots streaming a 6–12 column radius, that costs seconds of CPU per second.

**Decision.**
- **What the server controls:** the server decides which columns a client has (announce and
  unload, nearest first, byte-budgeted).
- **Unmodified columns** are sent as 14-byte *generate* tokens.
- **Verification by hashes:** the server sends real chunk hashes for every column it has loaded
  anyway (its 5 × 5 simulation radius per player). One random streamed column per client per
  second is hashed on a worker as a spot audit.
- **Full data:** edited columns, and any chunk whose hash doesn't match, are sent as RLE
  `ChunkData`.
- **Worst-case switch:** `--stream-full` sends everything as data.

**Measured (128 bots, Release).**

| Mode | Downstream per player | Tick average / p99 |
|---|---|---|
| Hybrid | 11.4 KB/s | 5.3 / 7.6 ms |
| `--stream-full` | 32.4 KB/s steady, 55 KB/s including join bursts, worst second 64 KB/s | 9.3 / 15.5 ms |

The full-data mode sits at the 32 KB/s target before any gameplay traffic exists. Hybrid leaves
two-thirds of the budget for combat and AI.

**Consequences.**
- **Client trust:** a client that skips verification can only fool itself. Movement is
  authoritative and replayed on the server's voxels.
- **Determinism is now load-bearing:** golden tests (ADR-0006) and the spot audits catch drift.
  A mismatch costs one chunk download, not a desync.
- **Edits:** Stage 3+ edits use the existing data path (version bump → hashes + `ChunkData`) with
  no protocol change. Heavily edited areas (player hubs) will lean toward full data, which the
  budgeter already handles.
