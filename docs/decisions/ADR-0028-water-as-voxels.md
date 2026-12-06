# ADR-0028: Water as voxels, levels in the shape bits, flow without infinite sources

**Status:** accepted (water, 2026-12-05)

**Context.**
- The project owner asked for lakes and streams, chose simple flow, swimming with breath, and
  streams that follow the land.
- Voxels have 12 material bits, 3 shape bits, 2 height bits and 2 orientation bits. Saves,
  streaming, chunk hashes and stamps all move voxels and nothing else.
- Generation must stay deterministic per column, and the server is authoritative over edits.

**Decision.**
- **Water is a block** (`render: "liquid"`), so every existing path carries it unchanged.
- **The level reuses the shape bits:** `Full` is a source, and `Partial` 75 / 50 / 25 % are flowing
  levels 1 to 3. Water with water above it fills its cell. No new voxel bits, no side table.
  The ramp and corner shapes are sloped sources, used at one-block steps in streams (added
  2026-12-05).
- **Generated water is all sources,** planned per region by `WaterPlanner`. Lakes get a raised rim
  and streams raised banks, so generated water is closed in and never needs to flow on its own.
- **Flow runs on the server only,** triggered by edits, at 4 Hz with a cell budget per realm.
  The results are ordinary edits, so clients just apply `BlockUpdate`s.
- **No rule ever makes a source:** flowing water spreads at most three cells from its feed and
  drains when the feed goes. There's no infinite-water trick.
- **Drowning goes through `applyHit`** as exact damage with a cause, so death, events and scripts
  work the usual way. `SelfVitals` carries breath (protocol 10).

**Consequences.**
- Water costs nothing where nobody edits: no per-tick scan, no extra network traffic.
- Generated geometry has to hold its water. The worldgen tests check every lake and stream for
  leaks, and the Stamp Builder warns about spills.
- Water can't fill a basin larger than three cells from a source. Moats and pools are made of
  sources (in stamps), not by letting water run in.
- A flowing cell's level can only be 1 to 3, so no deeper "pressure" or currents. Swimming has no
  push from a current.
- Columns saved before water keep their old ground, so a lake can end in a straight cut there.
