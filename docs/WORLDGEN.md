# World generation

`bq/worldgen/` (Shared). Everything is a pure function of **seed + content + coordinates**. Any chunk
can be generated in any order, on any thread, on client or server, with bit-identical results.

```
TerrainShaper  climate noise → biome weights → blended natural height
StampPlacer    one POI per placement region, chosen and positioned from hash(seed, region)
WorldGenerator height (POI-levelled) → quantise → ramps/corners → step helpers → columns
               → caves (only systems with an entrance) → trees → stamp voxels + foundation skirts → compact chunks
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
| `biome_buffer` | 0.3 | climate-space width of the buffer biome between biomes that may not touch ([Biome rules](#biome-rules)) |
| `roll_scale` / `detail_scale` / `ridge_scale` | 220 / 40 / 260 | noise feature sizes in metres |
| `partial_max_slope` | 0.45 | below this slope (m/m) the surface uses 0.25 m partial blocks |
| `ramp_max_slope` | 1.35 | between the two, surfaces use whole blocks + ramps; above, cliffs |
| `stone` | `"stone"` | deep fill block |
| `poi_region_size` | 128 | metres per placement region (≤ 1 POI each) |
| `poi_density` | 0.6 | chance a region tries to place a POI |
| `caves.{enabled, scale, threshold, min_depth, floor_y}` | on, 36, 0.075, 5, −56 | tunnel shape and limits |
| `caves.region` | 128 | metres per cave region (64..512, a multiple of 32); caves never cross its edge |
| `caves.edge_taper` | 8 | metres inside a region's edge over which tunnels pinch shut |
| `caves.min_volume` | 120 | cave systems with fewer cells are not carved |
| `caves.entrance_max_depth` | 24 | a system whose highest cell is deeper than this under the surface is not carved |
| `caves.max_entrances` | 4 | most entrances one system may get (1..16); extra ones reach parts the first can't |
| `caves.min_height` | 3 | every cave space and entrance tunnel is at least this many blocks tall (2..8) |
| `caves.spawn_clearance` | 64 | metres around world spawn (0, 0) with no caves |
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
| `neighbors` | biomes this one may touch (empty or missing = any) |
| `stream_width`, `stream_depth`, `stream_max_length` | streams springing here: half width (m), blocks deep in the middle (1..4), length (m); 0 = the `world.json` water value |
| `foliage_density`, `resource_density` | × the density of `ground` features / of `replace_surface`, `embedded` and `cave_floor` features (default 1) |
| `feature_density` | `{ "feature": multiplier }`, replaces the multiplier above for that feature |
| `stamp_density` | × `poi_density` for regions centred in this biome (default 1) |
| `stamp_weights` | `{ "stamp id or type": multiplier }` × that stamp's `placement.weight` here |

See [Biome rules](#biome-rules). Shape parameters are **blended** across neighbouring biomes, and the noise fields are shared, so
borders never form cliffs. Surface materials come from the nearest biome. Adding a biome is a pure
data change.

## Biome rules

Every rule lives on the biome in `biomes.json`; the defaults leave generation exactly as without
them (the golden chunk test in `test_worldgen.cpp` holds).

**Neighbours.** `neighbors` lists the biomes a biome may touch. Two biomes may touch only if each
allows the other (an empty list allows everything). For each pair that may not touch, loading picks
a **buffer biome**: one that may touch both, nearest the pair's midpoint in climate space (none →
a load error naming the pair). `TerrainShaper` then pulls the buffer's climate distance in near
the pair's border: where the squared distances to the two differ by less than
`|ab| · biome_buffer`, the buffer biome is the nearest. Its distance is
`min(own, max(d_a, d_b) − |ab| · biome_buffer + 4 · max(0, min(d_a, d_b) − d_other))`, where `d_other`
is the nearest third biome: where some other biome is nearer than both, a and b would not meet, and
the pull fades. Every term is continuous, so heights still blend into and out of the buffer with no
cliff. `biome_buffer` is the strip's width in climate units (0.3 ≈
100 m at the shipped `climate_scale`). `biomeAt` and `sample` use the same distances, so streams,
lakes, stamps and features all see the buffer. Shipped: desert touches only plains, hills and
mountains; snow touches only forest, hills and mountains.

**Trees and foliage.** `tree_density` places trees (below). `foliage_density` scales every
`ground` feature (grass, flowers, ferns, flax...) in the biome; `resource_density` scales
`replace_surface`, `embedded` and `cave_floor` features (clay, ore, crystals); `feature_density`
sets one feature's multiplier by name, replacing the other two. A feature's effective chance per
column is `density × multiplier` (capped at 1 by the hash test), and its own `biomes` list still
applies.

**Rivers.** `stream_weight` scales the chance of a spring; the spring's biome also sets the
stream's `stream_width`, `stream_depth` (deepest in the middle, tapering to one block at the edges;
ponds are a block deeper at their centre) and `stream_max_length`. Shipped: plains rivers are
wider (1.6), 2 deep and up to 400 m; forest streams are 2 deep; mountain streams are narrow (0.8)
and at most 200 m. `lake_weight` still scales lakes ([WATER.md](WATER.md#world-generation)).

**Stamps.** `stamp_density` scales `poi_density` for a region whose centre is in the biome, and
`stamp_weights` multiplies the `placement.weight` of a stamp (by id, e.g. `camp_small`, or by type,
e.g. `camp`) when choosing which stamp goes there. A stamp's `placement.biomes` still decides
where it is allowed.

`tests/test_biome_rules.cpp` covers parsing, the buffers (no forbidden pair touches across a 768 m
area, and the terrain stays continuous), the densities, the stream sizes and the stamp rules.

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
one block deep by default, with falls where the surface drops a block) per region. It changes the height grid
after POI leveling, and the fill puts a bed block under water sources. Caves stay 2 cells away from
water, and trees skip it. A one-block step in a stream gets a ramp-shaped water cell on its upper
side. Everything is in [WATER.md](WATER.md#world-generation).

## Caves

Players can't dig, so **every cave connects to the surface**: a cave nobody can walk into is never
generated. `CavePlanner` plans caves per **cave region** (`caves.region` metres square), once, and
caches the result; `generateColumn` applies it.

1. **Carve test:** two-field "spaghetti" tunnels, open where both 3D noise fields are within
   `threshold` of zero, sampled every 4 m and interpolated. Only between `floor_y` and `min_depth`
   below the surface; never under a POI or its blend band, within 2 m of water, or within
   `spawn_clearance` of world spawn. The threshold narrows to nothing across `edge_taper` metres
   inside the region's edge, so tunnels pinch shut there and every region's caves are
   self-contained (the result never depends on which chunk asks first).
2. **Minimum height:** every vertical run of carved cells is made at least `min_height` blocks
   tall: its ceiling rises as far as `min_depth` allows, then its floor drops; a run that still
   can't fit is filled. Growing stays inside columns that were already carved, so regions stay
   self-contained.
3. **Cave systems:** a 6-connected flood fill at full voxel resolution splits the open cells into
   systems.
4. **Entrances:** a system with at least `min_volume` cells whose highest **floor cell** (open,
   with rock under it, nearest the surface above it) is within `entrance_max_depth` gets one
   entrance: a 3-wide tunnel with `min_height` m of headroom that climbs one block per block on **ramps**
   (walkable without jumping) from that floor cell until it meets the ground. Starting from a floor
   cell means the way out is level with ground a walker stands on, never a drop they can't climb.
   Side columns where the ground is lower than the tunnel get no ramp (just open air), so the mouth
   is a clean opening. The direction is the first of N/E/S/W (in hash order) whose path
   stays 3 m inside the region, clear of POIs and water, never touches another cave system
   or another entrance tunnel, and has rock under every ramp. Where the headroom would leave a
   roof one block thick, the tunnel opens to the sky there instead, and a surface ramp whose
   high side a mouth opened is removed (it would lean on air). Ramps keep the material they cut through (stone where they cross
   open cave, or for blocks that can't be ramps).
5. **No traps:** every spot a player can reach must have a walk back out. The planner builds a
   walking graph over the system and its tunnels: a **standable** cell is open, with solid below
   and open above; a walker moves on the level, steps or jumps up one block (with a third open
   cell above), or walks off a ledge and falls to the first floor below. Cells that can't walk
   back to the open air are traps, and each pass fixes them in this order:
   - add another entrance (up to `max_entrances`) from the trapped floor nearest the surface;
   - otherwise fill the foot of each drop from a safe spot into a trap, up to one block below
     the ledge, so a stair builds up one step per pass. The ceiling over the step rises to keep
     `min_height` of room (where there's rock to cut within `min_depth` and nothing else is
     touched); otherwise the step is lower;
   - finally fill any cells the stairs cut off from every entrance.
   A system that still has traps after 160 passes isn't carved.
6. **Everything else is not carved:** systems that are too small, too deep or have no room for an
   entrance stay solid rock.

Trees never grow on or right beside a cave mouth. The surface the planner works from is the same
POI-levelled, water-shaped height as the column's height grid, run through the same surface
shaping (partials, ramps, cliffs) as `generateColumn`, so the planner knows the exact top block.
A region takes about 110 ms on average to plan (Dev build; the slowest about 230 ms); a region is
computed once even when several worker threads ask for it at the same time.

`tests/test_caves.cpp` generates three whole regions and flood-fills from the sky through every
passable cell: every underground open cell must be reached. It also walks a character (no jump
input) from the start of every entrance in four regions: each must come out on the surface.
Another checks every air run the planner keeps in four regions: none is under `min_height`. A
third test builds the same walking graph from the voxels a column actually generates and checks
that every underground spot a walker can reach from the sky can also walk back to it. In the
test world about 80% of the noise's cave cells are kept; most of the rest are in systems deeper
than `entrance_max_depth`, and about 1.5% become stairs.

Caves have no sky light (sky visibility 0). A faint, cool cave light that is the same day and night
(`FrameView::caveLight`, [WORLD_ENGINE.md](WORLD_ENGINE.md#lighting-shadersvoxelfraghlsl-no-shadow-map-adr-0007))
keeps their shape readable; torches and other lights are still needed to see them properly.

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
