# ADR-0010: Absolute, quantised, priority-budgeted snapshots (no delta compression yet)

**Status:** accepted (Stage 2, 2026-11-30)

**Context.** With 128 players, a naive "everyone gets everyone every tick" costs
128 × 127 × 20 updates per second. Delta compression against acknowledged baselines shrinks
updates, but needs per-client baseline history and ack tracking, and it's fragile under loss.
That's a lot of machinery to build before we know we need it.

**Decision.**
- **Area of interest:** 128 m with 16 m hysteresis. Spawn and despawn are reliable.
- **Entity update:** each one is a fixed **12 bytes**: id, x/z as i24 and y as i16 (all 1/32 m),
  yaw u8, flags u8. These are absolute values, so a lost packet never corrupts anything.
- **Budget:** one unreliable sequenced snapshot per client per tick, filled up to a byte budget
  (1100 B).
  - Filled in order of a distance-weighted priority accumulator.
  - Unchanged entities are skipped, with a 1 Hz refresh.
- **Own state:** the client's own state is exact (f32) for reconciliation.

**Consequences.**
- **Bounded bandwidth:** per-client bandwidth is bounded by the budget whatever the crowd.
  Measured: 11.4 KB/s per player down with 128 bots, 40–80 of them in each player's view.
- **Crowds:** far or crowded entities update less often (worst observed gap 0.2 s with 127 others
  in a 20 m circle). Interpolation hides this.
- **Upgrade path:** delta compression or smaller relative encodings can replace the 12-byte
  update later without changing the AOI or priority design. The snapshot builder already appends
  updates one at a time against the budget.
