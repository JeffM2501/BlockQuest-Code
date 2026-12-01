# ADR-0013: Gathering through node blocks that regrow, replicated as BlockUpdate

**Status:** accepted (Stage 3, 2026-11-30)

**Context.** Players gather materials from the world. Options: free terrain mining, separate
resource entities, or special blocks. The world streams as "generate locally" tokens plus hashes
(ADR-0009), so every edit makes a column "modified": late joiners must download it as data, and
under Stage 2 an edit re-sent whole chunks to everyone who had the column.

**Decision.**
- **Nodes are blocks** with a `gather` definition (drops, time, tool, depleted block, regrow
  time). Worldgen places them deterministically from `worldgen/features.json`, like trees.
- **Deplete and regrow.** Gathering swaps the node for its depleted block and starts a server
  timer that restores it (only if the cell is still the depleted block). Chests work the same
  way with `loot` (opened block, refill). There is no general terrain editing; props are the only
  player-built blocks.
- **Small edits travel as `BlockUpdate {x, y, z, voxel}`** (16 bytes) on the stream channel, to
  every client that already has the column. The streamer then records the new column version as
  delivered, so it doesn't push the chunk again. Clients edit the voxel in place and remesh that
  chunk and its neighbours. A client that missed an edit, or gets the column later, receives it
  as `ChunkData` through the existing stale-column path.

**Consequences.**
- An edit costs one 16-byte message per nearby client instead of ~2–6 KB of chunk data.
- The world stays mostly "generated": only touched columns are pinned and sent as data to new
  players. Busy areas (a popular ore field) will be modified, which is acceptable.
- Regrow timers are in memory: a server restart restores every node (no persistence until a later
  stage).
- Clients may briefly disagree when an update races a hash audit; the audit then requests data and
  converges.
- Bots get node positions by regenerating columns (`NodeIndex`), which doesn't know about edits.
  They sometimes walk to depleted nodes; the server refuses those, as it would a real client.
