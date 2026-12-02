# ADR-0020: Navigation on a grid of voxel floors

**Status:** accepted (Stage 5, 2026-12-01)

**Context.**
- Creatures must chase players across voxel terrain and dungeon rooms: 0.25 / 0.5 m partial
  steps, ramps, single-block ledges and drops, without walking into walls or cutting corners.
- The world is already a 1 m grid and the character controller already defines what can be walked.
- Navmeshes (Recast-style) are the usual answer but are heavy to rebuild when blocks change.

**Decision.**
- **Floors.** A `NavGrid` per realm stores, for each 1 m cell column, up to four floors: solid
  tops with 1.8 m of head room, with heights in quarters of a metre.
- **Edges.** Moves to the 8 neighbours are classified by height:
  - walk: the surfaces meet within 0.5 m at the shared edge, which makes ramps join;
  - jump: a rise of up to 1 m, with head room;
  - drop: down up to 3 m.

  Diagonals need both side cells passable.
- **Caching.** Floors are computed per 32 × 32 column on first use, straight from the server's
  chunks, and rebuilt when the column's version changes.
- **Search.** A\* with an octile heuristic, a node cap and a radius cap, a partial path when the
  goal is unreachable, and line-of-walk smoothing.
- **Budget.** 24 searches per tick for all creatures.

**Consequences.**
- Works the same in the overworld and in dungeons, and edits (props, the boss seal) are picked up
  automatically.
- Agents are treated as 1 m wide. Wide bosses rely on spacious rooms. Smoothing checks a
  shoulder line either side.
- Big open areas cost more nodes than a navmesh would. The node and radius caps keep the cost
  bounded; profile again when the creature count grows (Stage 6 load).
