# ADR-0024: Region files store only edited chunks, rewritten whole

**Status:** accepted (Stage 6A, 2026-12-01)

**Context.**
- World edits (mined blocks, placed props, the dev portal) lived only in memory.
- The world is generated from its seed, so only differences need saving.
- The spec asks for binary region files.

**Decision.**
- One file per 32 × 32 columns, `regions/r.<rx>.<rz>.bqr`. For each edited column it holds its
  version and its edited chunks, each in the standard chunk blob (RLE). Unedited chunks are
  regenerated from the seed.
- A save rewrites the whole region to a temporary file and renames it over the old one. Edits are
  sparse, so regions stay small, and the rename makes every save atomic. We chose this over a
  sector-allocated format with in-place updates.
- Loading lays the saved chunks over a freshly generated column on the job worker; the column
  keeps its version and stays pinned. Clients are unaffected: edited columns already stream as
  full data (ADR-0009).
- Regrowth / refill timers and placed props change only together with voxel edits. They are saved
  in the game database (`world_timers`, `world_props`) in the same I/O job as the region files.
- Dungeon instances are not saved.

**Consequences.**
- Crash-safe saves, a simple format, and tiny files for a typical world.
- A region whose columns are edited constantly is rewritten every 5 s; fine at our sizes.
  Sector allocation can come later if profiles show it.
- A corrupt file is set aside (`.corrupt`) and rebuilt from the server's copy rather than stopping
  the server.
