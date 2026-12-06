# World generation

`bq/worldgen/` (Shared). Everything is a pure function of **seed + content + coordinates**. Any chunk
can be generated in any order, on any thread, on client or server, with bit-identical results.

```
TerrainShaper  climate noise → biome weights → blended natural height
StampPlacer    one POI per placement region, chosen and positioned from hash(seed, region)
WorldGenerator height (POI-levelled) → quantise → ramps/corners → step helpers → columns
               → caves → trees → stamp voxels + foundation skirts → compact chunks
```

## Determinism (ADR-0006)

- **Own noise** (`Noise.h`):
  - Hashing is integer SplitMix64 (`hashCoords`).
  - Gradient noise uses 8 unit 2D gradients rotated 22.5° off-axis. Axis-aligned gradients drew
    straight ridge seams.
  - The 3D noise uses 12 edge gradients, a quintic fade, fBm, and a ridged multifractal.
- **Float rules:** no transcendentals or `std::` distributions; only `+ − × floor`, plus `sqrt` (exactly
  rounded) for POI blend distances. Premake disables FMA contraction on GCC/Clang
  (`-ffp-contract=off`); MSVC `/fp:precise` doesn't contract.
- **Golden values** in `tests/test_worldgen.cpp` pin the noise outputs (as float bit patterns) and
  one full chunk hash. Debug and Release produce identical bits. If you change the noise on
  purpose, every world changes: update the goldens and bump the protocol version.
- **Content hash:** the client/server content hash covers `assets:/data/**` (including these
  worldgen files) and `assets:/stamps/**`, so a mismatch is rejected at connect.

## Data files (`assets/data/worldgen/`)

**`world.json`**

| Field | Default | Meaning |
|---|---|---|
| `sea_level` | 28 | world Y of terrain height 0 |
| `climate_scale` | 700 | metres per climate (biome) feature |
| `biome_blend` | 0.35 | width of the biome transition band in climate space (squared units) |
| `roll_scale` / `detail_scale` / `ridge_scale` | 220 / 40 / 260 | noise feature sizes in metres |
| `partial_max_slope` | 0.45 | below this slope (m/m) the surface uses 0.25 m partial blocks |
| `ramp_max_slope` | 1.35 | between the two, surfaces use whole blocks + ramps; above, cliffs |
| `stone` | `"stone"` | deep fill block |
| `poi_region_size` | 128 | metres per placement region (≤ 1 POI each) |
| `poi_density` | 0.6 | chance a region tries to place a POI |
| `caves.{enabled, scale, threshold, min_depth, floor_y}` | on, 36, 0.075, 5, −56 | tunnel shape and limits |
| `water.{...}` | see [WATER.md](WATER.md#world-generation) | lakes and streams: regions, chances, sizes, beds |

**`biomes.json`**: `{ "biomes": [ ... ] }`

| Field | Meaning |
|---|---|
| `name` | id (referenced by stamp `placement.biomes`) |
| `climate` | `[temperature, moisture]` in −1..1; the nearest biome in climate space wins |
| `map_color` | `"#RRGGBB"` for `world_preview` maps |
| `base_height`, `roll_amp`, `detail_amp`, `ridge_amp` | height = sea_level + base + roll·rollAmp + detail·detailAmp + ridge·ridgeAmp |
| `surface`, `subsurface`, `subsurface_depth` | block names for the top layers |
| `tree_density`, `tree_log`, `tree_leaves` | trees per column (0..0.1) |
| `lake_weight`, `stream_weight` | × the lake and spring chances (default 1; 0 = none) |

Shape parameters are **blended** across neighbouring biomes, and the noise fields are shared, so
borders never form cliffs. Surface materials come from the nearest biome. Adding a biome is a pure
data change.

## Surface shaping (partials, ramps, step helpers)

Per column, from a 40 × 40 height grid (the chunk plus a 4 m margin):

1. **Slope** = the larger of the x and z central differences.
2. **Gentle** (`< partial_max_slope`): the height is rounded to **0.25 m**, so the top cell becomes a
   Partial block (25/50/75%).
3. **Moderate** (up to `ramp_max_slope`): the height is rounded to whole metres. A cell becomes:
   - a **Ramp** when exactly one cardinal neighbour is a block higher;
   - an **InnerCorner** when two adjacent cardinal neighbours are;
   - an **OuterCorner** when only one diagonal neighbour is.

   Only surface blocks with `allow_ramp` get these shapes.
4. **Step helpers:** a cell at the foot of a 0.75–1.5 m rise that didn't get a ramp is raised by up
   to 0.5 m with a partial block. A 1 m step becomes two 0.5 m steps, which characters auto-step.
5. **Steep** slopes stay stepped full blocks: cliffs read as cliffs.

Shapes and helpers are decided from the *original* quantised heights only, so neighbouring chunks
agree. `tests/test_worldgen.cpp` walks a character in 8 directions across generated terrain without
jumping. On gentle terrain it covers more than 95% of the distance (99.6% measured).

## Lakes and streams

`WaterPlanner` plans lakes (a bowl and a raised rim) and streams (steepest descent from a spring,
one block deep, with falls where the surface drops a block) per region. It changes the height grid
after POI leveling, and the fill puts a bed block under water sources. Caves stay 2 cells away from
water, and trees skip it. A one-block step in a stream gets a ramp-shaped water cell on its upper
side. Everything is in [WATER.md](WATER.md#world-generation).

## Caves

Two-field "spaghetti" tunnels: carve where both 3D noise fields are within `threshold` of zero.
- **Sampling:** every 4 m and interpolated.
- **Depth:** only between `floor_y` and `min_depth` below the surface.
- **POIs:** never under a POI or its blend band.

Caves have no sky light (sky visibility 0), so they are dark except near lights.

## Trees

A per-column hash below `tree_density` places a tree, but only on gentle, whole-metre ground outside
POI bands. Trunks are 4–6 m with a small layered canopy. Tree roots in the 2 m margin are evaluated
too, so canopies cross chunk borders consistently.

## Resource features (Stage 3)

After trees and before stamps, each feature in `data/worldgen/features.json` gets one attempt per
column: the column's coordinate hash, mixed with a salt from the feature's name, below `density`
places it, never within a POI band. Each column is hashed once, so many features stay cheap. Placement kinds:

| Placement | Rule | Used for |
|---|---|---|
| `ground` | on a full or partial `on` block with air above (plants on partials are lowered onto the surface by the mesher) | flax, wildflowers, decorative foliage |
| `replace_surface` | swaps a full `on` surface block | clay patches |
| `embedded` | swaps an `on` block a hashed depth (0–`depth`) below the surface, only if it touches air | copper, coal and iron ore on cliffs, mountains and cave walls |
| `cave_floor` | on the first `on` block with air above, from 3 m below the surface down to `depth` | amethyst clusters |

Features only touch voxels inside the chunk being generated, so they never depend on a neighbour.
Then, during the stamp pass, `loot_chest` markers become the `loot_chest_block` (chests), and
`crafting_station` markers whose tag names a block place it (outposts get a workbench and forge,
shrines a runeforge). Snow-biome trees now use `pine_log`.

**Decorative foliage:** 17 non-solid, `replaceable` cross plants from the 16×16 sprites (three
grasses, two ferns, daisy, aster, lupine, forget-me-not, goldenrod, thistle, two mushrooms, sedge,
cactus, aloe, sagebrush), each a `ground` feature with its own biomes and density. They run after
the resource features, so a resource node keeps its cell. The 16×32 tall plants are still skipped.

Node blocks are ordinary blocks with a `gather` definition; see
[ITEMS_AND_CRAFTING.md](ITEMS_AND_CRAFTING.md#gathering-chests-and-props).

## Tools

- `scripts/world_preview.ps1 [-Seed N] [-Radius m] [-Scale m/px]` writes a top-down map to
  `cache/debug/world_preview.png`. It shows biome colours with hill shading and POI footprints
  coloured by type (camp orange, ruin purple, shrine cyan, outpost red) and outlined in black.
- The server logs the POI count and a **placement digest** for 1 km around spawn at startup. The
  client logs the same digest for its seed, so equal digests mean both sides placed identical POIs.
