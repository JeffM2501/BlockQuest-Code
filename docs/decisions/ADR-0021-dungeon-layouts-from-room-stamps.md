# ADR-0021: Dungeon layouts assembled from room stamps, generated on both sides

**Status:** accepted (Stage 5, 2026-12-01)

**Context.**
- Dungeons should be replayable. Hand-building whole dungeons as single stamps also doesn't
  scale before the Stage 7 Stamp Builder.
- The client already builds overworld terrain from the seed (hybrid streaming, ADR-0009). Doing
  the same for dungeons avoids streaming every instance's voxels.

**Decision.**
- **Rooms are stamps.** They carry `type: "dungeon_room"`, a role and doorways.
- **Dungeon definitions** pool rooms by role.
- **The assembler** (`assembleDungeon`) grows a main chain from the entrance to the boss room,
  then adds treasure branches:
  - doors join cell to cell, with rooms rotated in quarter turns;
  - rooms never overlap;
  - a seeded splitmix RNG drives it, with up to 16 attempts.
- **`DungeonGenerator`** turns a layout into columns: solid rock with the rooms carved in,
  unused doors walled, and marker blocks placed.
- **Shared code.** Both live in Shared and depend only on `(definition, stamps, seed)`. The server
  sends the seed in `RealmChange`, and the client generates the same columns locally. The
  streamer's hash audits verify them as for terrain.
- **Edits.** Runtime changes (the boss seal, the exit portal) go out as `BlockUpdate` / chunk
  data like any other edit.

**Consequences.**
- Every run is a different crypt, and there are no per-instance voxel downloads.
- Room authors work in the existing stamp format. A generator script keeps the crypt's rooms
  consistent until the Stamp Builder.
- Client and server must have the same dungeon data. The content hash already enforces that.
- Layout tests run every room through the nav grid, so content changes that cut off a room fail
  in CI.
