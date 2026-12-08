# ADR-0030: Town layouts in Lua, run by both the server and the client

**Status:** accepted (towns and cities, 2026-12-08)

**Context.**
- The project owner asked for big towns and cities built from many stamp parts, with layout logic
  in Lua so new town types need no engine changes. They also asked for districts, walls, per-biome
  part sets and an underground town.
- Until now Lua ran only on the server, for gameplay ([SCRIPTING.md](../SCRIPTING.md)).
  Worldgen was C++ and deterministic: the client generates the same terrain from the seed and
  only receives edits (ADR-0006, ADR-0009).
- A town changes the terrain under it (levelling, foundations, roads), so every machine that
  generates a chunk must know the town's layout exactly.

**Decision.**
- **Town layouts are worldgen, and both sides run them.** The client and the server run the same
  scripts from `assets/data/towns` on the same seed. The scripts are under `assets:/data`, so the
  content hash both sides compare already covers them.
- **Each layout gets a fresh, closed Lua state**, separate from the gameplay host:
  - only the base, string, table, math and utf8 libraries;
  - no `load`, file access, `collectgarbage`, `math.random` or transcendental math;
  - a seeded `ctx.rng`;
  - a 64 MB allocator cap and a 50 million instruction count hook.
- **The engine owns everything that touches voxels.** Scripts only call `ctx.place`, `ctx.road`
  and `ctx.plaza`. The planner checks overlaps, the square, slopes and heights. Parts then go
  through the existing POI path (`placementsTouching`), so levelling, foundations, markers, caves,
  trees and the preview all work unchanged.
- **Table order is fixed:** the Lua string hash seed is a build-time constant
  (`luai_makeseed` in `premake/deps.lua`), so `pairs` iterates the same on every machine.
- **A layout is computed once per region** (a shared future) and cached. Sites need no Lua.

**Consequences.**
- Designers add town types and scripts without touching C++, and the Editor's Town tab runs the
  same planner, so what they see is what both sides generate.
- A script that behaves differently on two machines would desync terrain. The sandbox removes the
  known sources: random numbers, floating-point functions that libm computes differently, table
  order and time. `test_towns` checks repeatability in fresh states. Audits and region hashes
  (ADR-0009) would catch drift in play.
- A layout costs 0.1–0.3 s (a city is about 400 parts). It runs on a chunk worker the first time
  something touches the town, and that worker's other chunks wait for it.
- A script error or a too-small layout drops the town (logged on both sides), instead of
  failing the world.
