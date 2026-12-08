# Water

Lakes and streams in the generated world, water that flows when the world is edited, swimming,
breath and drowning, and how water is drawn. The decision record is
[ADR-0028](decisions/ADR-0028-water-as-voxels.md).

## Contents

- [The water block and its levels](#the-water-block-and-its-levels)
- [World generation](#world-generation)
- [Flow on the server](#flow-on-the-server)
- [Swimming](#swimming)
- [Breath and drowning](#breath-and-drowning)
- [Creatures and the nav grid](#creatures-and-the-nav-grid)
- [Drawing water](#drawing-water)
- [Stamps](#stamps)
- [Testing](#testing)

## The water block and its levels

Water is a voxel like any other, so saving, streaming, chunk hashes and stamps carry it with no
special path.

- **The block** is `water` (id 64) in `assets/data/blocks/core.json`, with `"render": "liquid"`.
  - A liquid block is never `solid` (setting it is an error); it allows partial shapes and no ramps.
  - Raycasts and line of sight pass through it, as they do through `replaceable` blocks.
  - `BlockRegistry::liquid()` answers "is this water?".
- **The level is in the shape bits** (`bq/world/Water.h`), so it needs no new voxel bits:

  | Voxel | Level | Meaning | Surface in the cell |
  |---|---|---|---|
  | shape `Full` | 0 | a **source**: generated lakes and streams, stamp water | 7/8 m |
  | `Partial` 75 % | 1 | flowing, 1 cell from its feed, or falling | 5/8 m |
  | `Partial` 50 % | 2 | flowing, 2 cells away | 3/8 m |
  | `Partial` 25 % | 3 | flowing, 3 cells away | 1/8 m |
  | `Ramp`, `InnerCorner`, `OuterCorner` | 0 | a **sloped source**: the top cell at a one-block step in a stream | 7/8 m on the high side, -1/8 m on the low side |

  Any water cell with water directly above it fills its whole cell (a fall, or the inside of a lake).
  A sloped source's low corners sit at -1/8 m, level with the water one block down, so the surface
  runs on without a step (see [Steps](#steps-one-block-ramps)).
- **Helpers:** `water::level`, `isSource`, `make(material, level)`, `topEighths`, `topMetres`;
  for slopes `sloped`, `cornerEighths`, `surfaceMetres(v, waterAbove, fx, fz)` and
  `slopedSource(material, lowCorners)`.
  `VoxelCollision::waterSurface(x, z, yLo, yHi)` gives the height of the water surface at a point,
  following slopes, so swimming, breath and the underwater tint see them.

## World generation

All of it is deterministic per column, like the rest of `WorldGenerator::generateColumn`
([WORLDGEN.md](WORLDGEN.md)). `WaterPlanner` (`bq/worldgen`) plans lakes and streams per region
and caches them behind a mutex, because columns are generated on worker threads.

**Settings** (`assets/data/worldgen/world.json` → `water`, all optional):

| Field | Default | Shipped | Notes |
|---|---|---|---|
| `enabled` | `true` | `true` | `false` turns off lakes and streams |
| `block`, `lake_bed`, `stream_bed` | `water`, `sand`, `gravel` | same | the water block must be a liquid |
| `lake_region` | 96 | 128 | metres; at most one lake per region |
| `lake_chance` | 0.45 | 0.5 | × the centre biome's `lake_weight` |
| `lake_radius` | `[7, 16]` | `[8, 26]` | metres, the long axis |
| `lake_depth` | `[2, 4]` | `[2, 5]` | blocks of water at the deepest point |
| `lake_max_relief` | 6 | 6 | a site whose shore varies more than this is skipped |
| `rim_width` | 3 | 3 | metres of bank blended back into the land |
| `stream_region` | 128 | 128 | metres; at most one spring per region |
| `stream_chance` | 0.6 | 0.6 | × the biome's `stream_weight` |
| `spring_min_height` | 6 | 6 | metres above `sea_level` a spring must sit |
| `stream_max_length` | 320 | 320 | metres before a stream ends in a pond |
| `stream_width` | 1.2 | 1.2 | half width of the water, metres |
| `bank_width` | 2.5 | 2.5 | metres of bank blended back into the land |

Biomes (`biomes.json`) add `lake_weight` and `stream_weight` (default 1; deserts ship 0), and
`stream_width`, `stream_depth` and `stream_max_length` for streams springing in them (0 or missing =
the values above; depth defaults to 1). See [WORLDGEN.md](WORLDGEN.md#biome-rules).

**Lakes:**
- A lake is an ellipse with a noisy shoreline, at a random site in its region.
- **Water level:** one block under the lowest of 24 samples round the shore.
- **Bowl:** inside the shore the ground drops to `level − depth`, deepest in the middle.
- **Rim:** within 2.5 m outside the shore, the ground is held at `level + 1` or higher, then blends
  back over `rim_width`. So the lake always holds its water.
- Sites with too much relief, or near a POI, get no lake.

**Streams:**
- A spring sits on high ground. From there the path follows steepest descent in 4 m steps,
  inside a forward cone. It may cut through up to 4 uphill steps (3 m of rise in all).
- **It ends** in a lake (its level clamped to the lake's), before a POI, or in a small pond
  (radius 3.5 m) when the ground stops falling or the length runs out.
- **The surface never rises.** Where it drops, a step forms halfway along the segment. A drop of
  exactly one block is a ramp; a bigger drop is a fall (both below).
- **The channel** is one block deep; its banks are held at `level + 1` near every segment, then
  blend back over `bank_width`.

**In the column:**
- The planner changes the height grid after POI leveling. Wet cells use whole blocks: no partials,
  ramps or step helpers.
- Fill: the bed block on top, then water sources up to the level.
- Caves don't cut within 2 cells of water, so lakes don't drain into them. Trees skip wet cells and
  their neighbours.
- **Queries:** `surfaceHeight()` is the ground (the bed, under water); `waterLevelAt()` and
  `wetAt()` say where the water is. Spawning uses `ColumnSource::dryNear()` to move players,
  creature spawners and merchants to the nearest dry ground.
- The world preview (`scripts\world_preview.ps1`) draws water blue, darker where it's deep.
- **Roads** cross streams on a bridge when the stream is wide enough, and ford narrower ones. They
  keep off lakes. See [WORLDGEN.md](WORLDGEN.md#roads).

**Saved worlds:** columns already saved keep their old ground, so a lake can end in a straight cut
at the edge of a saved area. Start dev worlds afresh to see water everywhere.

### Steps: one-block ramps

Where generated water steps down exactly one block, the upper side's top cell is a sloped source
(`WorldGenerator`, the fill), so the stream runs down a slope instead of over a wall of water:
- **Which corners dip:** a corner of an upper cell is low when any of the three other columns
  sharing it holds water exactly one block lower. One low side is a `Ramp`, one low corner an
  `InnerCorner`, three an `OuterCorner` (`water::slopedSource`).
- **What stays a fall:** two opposite low corners, all four, or a neighbour two or more blocks
  lower keep the plain source and its vertical face.
- **Depth:** a slope dips below its own cell, so where the bed is right under it the bed is dug
  one block deeper (more water under the slope).
- Flowing water from the server (spills) still falls straight down: only generated (and stamp)
  water uses ramp shapes.

### Falls: drops of two blocks or more

Where generated water drops two blocks or more, the column at the foot of the drop holds water up
to the upper surface (`fallTop` in `WorldGenerator`, the fill). So the stream pours down the face
into the lower channel, instead of stopping at the edge with its bed and the rock under it bare:
- **Which columns:** a wet column with a side neighbour (not a diagonal) whose water is two or
  more blocks higher. It fills to the highest such neighbour's level.
- **What it is:** still sources, stacked. Each cell with water above it is drawn full height, and
  the top one meets the upper surface flush, so the fall's face runs from the top down to the
  lower water.
- **What stays:** the column's own level (`waterLevelAt()`) is unchanged, and a column with a fall
  gets no ramp.

## Flow on the server

`WaterFlow` (`bq/sim/WaterFlow.h`) runs per realm, 4 times a second.

**What starts it:** every world edit goes through `GameServer::editVoxel`, which queues the cell
and its six neighbours. Gathering a node, picking up a prop and the dungeon seal all count.

**The rules,** for each queued cell:
- **Sources never change.** No rule makes a source, so two sources never make a third.
- **An open cell** (air, or a replaceable plant) **with water above** becomes falling water
  (level 1, drawn full height).
- **Otherwise** it takes 1 + the lowest level of its four side neighbours that rest on solid
  ground or on a source. A neighbour with water above it counts as level 0. A level above 3 is
  no water.
- **Flowing water with nothing feeding it** drains back to air.
- A change queues the cell's neighbours for the next flow tick, so water spreads, and drains, one
  cell per tick.

**What that gives:**
- Digging out a lake's bank spills three cells sideways (plus whatever falls), and filling the
  hole drains the spill.
- Water over a drop falls straight down and spreads three cells where it lands. A falling column
  never spreads sideways in mid-air.

**Limits:**
- 512 cells per realm per flow tick (`kWaterFlowBudget`); the rest wait.
- Only loaded columns flow. A cell in an unloaded column is dropped from the queue.

**Edits go through `editVoxel`,** so clients get the usual `BlockUpdate`, saves record the
cells, and the nav grid sees the column change.

**Gameplay rules:**
- A gathered node regrows over flowing water that ran into its hole, and the spill then drains.
- Props and stations can't be placed in water ("Can't place that in water").

**Known look:** a generated stream step is a source next to the air over the lower stretch. If
something near it is edited, a little flowing water forms over the lower stream (a cascade).
Sloped sources are sources too: they never drain or move, and they feed flowing water like any
other source.

## Swimming

`CharacterController` (Shared) does it, so client prediction and the server agree.

- **Submersion** is the fraction of the body under the water surface (`submersion()`).
- **At 0.5 or more, the character swims:**
  - Drag replaces gravity. Swim speed is 2.5 m/s, sprinting 3.5.
  - **Space rises** and **Left Ctrl dives** (the existing fly-down bit, so input didn't change).
    Otherwise the body floats with its head out of the water.
  - Pushing into a bank with Space held climbs out (step height 1.35 m while swimming).
- **Wading** (less than half under) slows walking, down to 60 % at waist depth.
- `CharacterState::submerged` holds the fraction; `swimming()` is true at 0.5 or more.

Params (`CharacterParams`): `swimSpeed` 2.5, `swimSprintSpeed` 3.5, `swimVertical` 2.6,
`swimStepHeight` 1.35, `wadeSlow` 0.6.

**Underwater** (the camera's eye in water), the client draws a deep blue tint with short fog
(from −18 m to 12 m), and the sky is hidden behind it.

## Breath and drowning

Server side, in `GameServer::tickBreath` (`GameServerCombat.cpp`):
- Breath lasts `breath_seconds` (game.json, default 10, 1–255).
- It drains while the eye (`feet + eyeHeight`) is under the water surface, and refills four times
  as fast in air (`kBreathRefillRate`).
- At 0, the player takes 10 % of max health every second (`kDrownDamageFraction`). This goes
  through `applyHit` as **exact** damage: no armour, ward, crits or blocks, though invulnerability
  still stops it.
- **The cause is "drowned":** the death message says "You drowned", and `OnPlayerDied` carries
  `cause = "drowned"` (`""` for other deaths).
- A dead player's breath is full again, ready for the respawn.

**On the wire:** `SelfVitals` gained `breath` (0–255, a fraction of full) and `maxBreath` (whole
seconds) in protocol 10 ([NETWORK_PROTOCOL.md](NETWORK_PROTOCOL.md)).

**HUD:** a light blue breath bar shows under stamina and mana while breath isn't full
(`player.breath` in `assets/ui/screens/hud.json`).

## Creatures and the nav grid

- **Not a floor:** water deeper than 0.5 m over a floor makes it no floor at all (`maxWade`).
  Creatures don't swim.
- **Shallow water** (0.5 m or less) is walkable but costs 2 more per step (`wadeCost`).
  `NavGrid::wetAt()` reports it.
- **So creatures stop at the edge.** A path to a player in deep water ends at the closest
  reachable cell on the shore. With no progress, the creature leashes home, as it does for any
  unreachable target ([AI_AND_NAVIGATION.md](AI_AND_NAVIGATION.md)).
- **Spawning:** a creature spawner over water moves to the nearest dry ground (within 24 m), once
  and for good.

## Drawing water

- **Mesher:** liquid faces go in their own index range, `ChunkMesh::waterIndices`, after the
  opaque ones in the same buffers.
  - **Top:** drawn where the cell above is neither water nor an opaque full cube.
  - **Sides:** drawn against non-water, non-opaque cells, and as a strip down to lower water next
    door (the falls). Each side runs between the two cells' surfaces along their shared edge, so a
    flat cell beside a slope closes the gap with a triangle and a slope meeting lower water
    leaves no wall.
  - **Slopes:** a sloped source's top is two triangles along its shape's diagonal, its corners
    from `water::cornerEighths`. The cell under a slope stops 1/8 m short where the slope dips,
    so nothing pokes through it.
  - **Bottom:** drawn too.
- **Renderer:** `m_waterPipeline` uses the voxel vertex shader with `water.frag.hlsl`, alpha
  blending, no culling (the surface shows from below) and no depth writes.
  - It draws after models, far chunks first.
  - `misc[3]` tells the shader the camera is under water.
- **`water.frag.hlsl`:**
  - ripple normals, the scrolling `water` texture darkened to 45 %;
  - a sun glint, and a fresnel mix toward the sky colour;
  - alpha from 0.72 to 0.95 (sides at least 0.78, 0.55 seen from below), then fog;
  - slopes (the diagonal normals 6 to 9) use the top texture scrolling downhill, with the glint
    and fresnel held down: a flat facet facing the sun or seen edge-on would otherwise flash white.
- **Caustics:** see [below](#caustics).
- **Art:** `assets/textures/blocks/water.png`, a 16 × 16 tileable ([ART_GUIDE.md](ART_GUIDE.md)).

### Caustics

Faces under water (lake and stream beds, banks, anything sunk in a pond) get moving bands of
focused sunlight.
- **The mesher** stores the water surface over each face in the vertex's top 8 bits (`waterTop`:
  0 = dry, else 1 + the surface's height above the chunk's floor in quarter metres). It's found by
  scanning up the water column in the padded mesh input. Water that reaches the top of the padding
  is taken to end one block above it, so a face just under a chunk boundary can read a little
  shallower than it is. Greedy merging keeps faces with different surfaces apart.
- **`voxel.frag.hlsl`** works out the depth per pixel (`waterTop − world.y`), so a wall that
  crosses the waterline gets caustics only below it.
  - The pattern is a tileable iterated-trig caustic in two layers (5 m tiles, different scales and
    speeds), thresholded into crisp lines.
  - Floors take it cast along the sun from the surface; walls take it on their own plane.
  - It dims the base light by up to 30 % and adds up to 2.4 × the sun's light in the bright lines.
  - It fades in over the first few centimetres under the surface and out with depth
    (`exp(−0.12 × depth)`), follows the sun's strength and facing, and needs some sky visibility.
    Sky visibility counts water as cover, so it only gates the effect lightly; caves and overhangs
    stay dark.
- From above, the water surface is mostly opaque, so caustics show faintly from the shore and
  clearly from under water.

## Stamps

The Stamp Builder places `water` like any block: fountains, moats, wells. Stamp water is all
sources.

The Problems panel warns about water that can spill once something near it changes:
- "water is open to the side or below": a side or the cell below is air, keep, or a replaceable
  plant inside the stamp;
- "water touches the stamp's edge": the water is on the edge, against unknown terrain.

## Testing

- **Worldgen** (`test_water_gen.cpp`):
  - lakes and streams appear and hold their water;
  - streams never rise, and their one-block steps are ramps over more water;
  - bigger drops are falls: a neighbour two or more blocks lower holds water up to the upper
    surface;
  - no water inside POIs;
  - the point queries agree with the voxels;
  - generation order doesn't change the result.
- **Mesher** (`test_mesher.cpp`): water goes in its own range, with faces only where they show;
  faces under water carry the surface height (caustics), dry faces don't; a ramp's shape for
  each set of low corners, and a one-block step drawn as a slope with no wall of water.
- **Movement** (`test_water_sim.cpp`): floating, diving and rising, swim speed and climbing out,
  slower wading.
- **Flow** (`test_water_flow.cpp`):
  - a spill of exactly three levels, which drains when the gap is closed;
  - two sources don't make a third;
  - falls drop straight and spread where they land;
  - the budget holds, and unloaded columns are left alone.
- **Server** (`test_water_server.cpp`, over ENet):
  - a pool spills and drains through `editVoxel` and the flow tick;
  - breath reaches the client and runs out;
  - drowning takes 10 % per second, and kills with the cause "drowned".
- **Nav** (`test_nav.cpp`): deep water isn't a floor; shallow water is, at a cost.
- **Stamps** (`test_edit_stamp.cpp`): the spill warnings.
- **By hand:**
  - `Client --no-connect --spawn-water lake` (or `stream`) puts you at the shore of the nearest
    lake or stream; `--spawn-water step` beside the nearest one-block step in a stream, facing
    it, and `--spawn-water fall` beside the nearest drop of two blocks or more; `--spawn-water dive` starts over the middle of the lake with Ctrl held, to see the bed and
    its caustics from under water.
  - `scripts\world_preview.ps1` shows where water lands.
