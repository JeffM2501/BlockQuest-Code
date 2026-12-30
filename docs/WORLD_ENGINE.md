# World engine: chunks, shapes, meshing, lighting

Stage 1 voxel runtime. Generation is covered in [WORLDGEN.md](WORLDGEN.md) and POIs in [STAMPS.md](STAMPS.md).

## Coordinates

- 1 voxel = 1 m. **+X east, +Y up, +Z south** (north is −Z).
- Chunks are 32³ (`kChunkSize`). Columns are all chunks sharing an x/z: rows `kMinChunkY..kMaxChunkY`
  = −2..5, so the world spans **y −64 .. +192**, unbounded in x/z.
- `bq/world/WorldCoords.h`: `floorDiv`, `localOf`, `chunkOf` (correct for negatives), hashes for
  `ChunkCoord`/`ColumnCoord`, and the `VoxelSampler` interface (read-only voxel access used by
  collision, meshing and tests).

## Chunk storage

`Chunk` (`schema/Chunk.h`) keeps the 32³ voxels compactly:

| Mode | When | Size |
|---|---|---|
| uniform | every voxel identical (all air, all stone) | one `Voxel` |
| palette | up to 256 distinct voxel values | 32 KB of `u8` indices + palette |
| raw | more than 256 distinct values | 128 KB |

`Chunk::fromVoxels` picks the smallest; `set()` upgrades as needed. The `BQCH` wire/disk format
(see [SCHEMAS.md](SCHEMAS.md)) is unchanged. A loaded 384 m view (~600 columns) holds ~70 MB of voxels.

## Shapes (`bq/world/VoxelShapes.h`)

The single source of truth for geometry. The mesher, collision and the character controller all
use it, so what you see is what you walk on.

Every non-empty shape is a solid with a **full square bottom** and a top surface given by four
**corner heights in quarter metres** (corner index `x + 2*z`: NW, NE, SW, SE), split into two
triangles along one diagonal:

| Shape | Corner heights (orientation N) | Top surface |
|---|---|---|
| Full | 4 4 4 4 | flat at 1.0 |
| Partial (h = 1..3) | h h h h | flat at 0.25 / 0.5 / 0.75 |
| Ramp | NW 4, NE 4, SW 0, SE 0 | rises toward the orientation |
| InnerCorner | NW 4, NE 4, SE 4, SW 0 | `max(ramp N, ramp E)`: high on two sides |
| OuterCorner | NE 4, others 0 | `min(ramp N, ramp E)`: one high corner |

Each orientation step (N → E → S → W) rotates the pattern 90° clockwise seen from above. Corner
shapes split along the diagonal through their odd corner, which makes the surface exactly the max/min
of the two ramps.

Queries:
- `surfaceHeight(v, fx, fz)`: the top height at a point.
- `maxSurfaceHeightInRect`: exact maximum over a footprint, used by collision.
- `sideProfile(geom, face)`: the side face as two edge heights, used for culling.
- `faceOccluded(a, face, b)`: a face is culled only when the neighbour's touching face **fully
  covers** it (for example, two same-facing ramps side by side hide each other's triangles, and a
  ramp's full-height back is hidden by a cube).

## Blocks (`bq/world/BlockRegistry.h`)

Flat lookup tables over `data/blocks/*.json`, indexed by material id:
- `solid`: collides.
- `render`:
  - `cube`: uses the shape bits and occludes neighbours.
  - `post`: a small centred box such as a torch or campfire. It never occludes, and is a full cell for collision if solid.
  - `liquid`: water. Not solid, drawn translucent in its own pass; the shape bits hold its level
    ([WATER.md](WATER.md)).
  - `none`.
- `light`: the block is a point light.

## Meshing (`bq/mesh/ChunkMesher.h`)

Pure CPU, runs on worker threads, unit-tested. Input is the chunk plus a one-voxel border (34³)
and the **column-top height** of every column in that 34 × 34 area.

- **Full cubes:** greedy meshing per face direction and slice. Faces merge only when material, all
  four AO values and sky visibility are equal, so lighting stays exact.
  Gather nodes never merge: each face is one cell, so the node being harvested can jiggle (below).
- **Partial / ramp / corner cells:** per-cell templates generated from `ShapeGeom`. The top surface
  is two triangles; the sides are trapezoids or triangles; the bottom is a quad. Each is culled with
  `faceOccluded`.
- **Posts:** a centred box (`post_size`). Emissive posts are emitted as `MeshLight`s.
- **Cross plants (Stage 3):** `render: "cross"` blocks emit two diagonal quads, each in both
  windings, with sprite corner bits for the texture. They never occlude neighbours. Emissive ones
  (amethyst) are lights too. A plant on a partial block is lowered onto the partial's top surface.
  In a chunk's bottom row positions can't go negative, so the chunk below, which holds the partial,
  draws that plant.
- **Ambient occlusion:** the classic per-vertex 3-neighbour rule (`side1 && side2 ? 0 : 3 − count`).
  Sloped tops count a neighbour as occluding if it rises above the vertex. Quads flip their split
  diagonal to avoid AO anisotropy.
- **Water:** liquid faces go in `ChunkMesh::waterIndices`, appended after the opaque indices in
  the same buffers. Tops sit at the level's height, sides step down to lower water (falls), and
  faces between two water cells are skipped. Ramp-shaped water (one-block steps in streams)
  slopes down to the water below ([WATER.md](WATER.md#drawing-water)).
- **Sky visibility (0–15):** per face, from how far below its column top the open cell is
  (`15 − 2·depth`). Caves, overhangs and interiors darken without any flood fill.

Vertex format, 8 bytes:

```
a: x(9) y(9) z(9)   chunk-local position in 1/8 m (every shape and post corner lands on this grid)
   normal(4)        index into kMeshNormals: ±X ±Y ±Z, then 4 45° slope normals
b: material(12) sky(4) ao(2) topHeight(3) cross(1) spriteUV(2) waterTop(8)
```

`topHeight` (Stage 3) is the cell's top in quarters (0 means a full 4), set on the sides of
partial and sloped cells, so the shader crops side textures from the top. `cross` and `spriteUV`
mark plant quads. On a gather node's cube face (`cross` clear) the `spriteUV` bits say which corner
of its cell each vertex is, along the face's two axes. The voxel vertex shader uses them to find
the cell's centre and jiggle the node you are harvesting: `FrameView::jiggle*` names the cell and a
per-axis scale (always ≥ 1, so the hidden faces against its neighbours never show). Textures and
lighting use the resting position. `waterTop` is 0 on dry faces; on a face that looks into water it is 1 + the
water surface's height above the chunk's floor in quarter metres, for the underwater caustics
([WATER.md](WATER.md#caustics)). Textures don't change the vertex size: UVs come from world position plus a
lookup buffer (see [TEXTURES.md](TEXTURES.md), ADR-0012).

## Streaming (`client/world/ClientWorld`)

- **Loading:** whole columns load within `view radius` (12 columns ≈ 384 m by default, adjustable
  in the overlay). Nearest columns go first, with a bias toward the view direction. Generation runs
  as `JobSystem` jobs (`bq/core/JobSystem.h`, hardware threads − 1).
- **Immutability:** columns don't change once generated. They are shared with mesh jobs through
  `shared_ptr`, so unloading never races with meshing.
- **Meshing:** a chunk is meshed once its 8 neighbouring columns are present, so borders, AO and
  culling are right the first time and nothing gets re-meshed. Chunks that are entirely air are
  skipped.
- **Unloading:** columns beyond radius + 2 unload (hysteresis), and the renderer frees their meshes.
- **Offline:** the client generates a circle of columns around the player from `game.json`'s
  seed.
- **Online (Stage 2, network mode):** the server decides which columns exist. The client
  generates only announced columns (with the server's seed) and checks them against server
  hashes. Columns the server sends as `ChunkData` replace the generated chunk and remesh it and
  its neighbours, and `ColumnUnload` drops columns. See [NETCODE.md](NETCODE.md#hybrid-hash-verified-chunk-streaming-chunkstreamerh-adr-0009).
- **Single-voxel edits (Stage 3):** a `BlockUpdate` (gathering, chests, props) edits the voxel in
  a copy of the column, keeps the edited chunk as a server override, and remeshes the chunk and its
  neighbours. If the column is still generating, the client requests that chunk from the server
  instead (ADR-0013).

## Rendering (`client/gpu/Renderer`)

- **Depth:** reversed-Z (D32F, clear 0, `GREATER_OR_EQUAL`) for precision across the 400+ m view.
- **Sky pass:** a full-screen triangle with a zenith/horizon gradient and a sun disc.
- **Chunk meshes:**
  - Sub-allocated from 32 MB GPU buffer pages, using a first-fit allocator with coalescing.
  - Uploaded through a persistent 16 MB staging buffer that is cycled each frame.
  - Creating per-chunk buffers instead cost about 1 ms each and caused visible hitches.
- **Drawing:** chunks are frustum-culled (side planes) and drawn front to back, one indexed draw
  each. The origin is pushed as a per-draw uniform.
- **Materials:** a storage buffer of linear colour + `tint_noise` + emissive strength. The shader adds
  per-voxel brightness variation so flat colours read as blocks; there are no textures until the art
  pipeline exists.
- **Water pass:** after models, far chunks first, with alpha blending, no culling and no depth
  writes (`water.frag.hlsl`). With the camera under water, fog closes in and tints blue.
- **Overlay:** ImGui draws in a second pass without depth.

### Lighting (`shaders/voxel.frag.hlsl`), no shadow map (ADR-0007)

```
sun     = sunColor · intensity · max(N·L, 0) · sky²
ambient = lerp(groundAmbient, skyAmbient, N.y) · (caveFloor + (1 − caveFloor) · sky²)
cave    = caveLight · (1 − sky²)
lit     = albedo · (sun + ambient + cave) · ao  +  Σ point lights  +  emissive
```

- **Point lights:** up to 64 per frame, the nearest emissive blocks within 96 m (torch, lantern,
  campfire, crystal).
  - Falloff: `window(d/r)² / (0.35 d² + 1)`.
  - Lit through AO only, not sky, so torches light caves.
  - `flicker` in the block definition animates the intensity.
- **Cave light:** `FrameView::caveLight` (linear RGB 0.05, 0.055, 0.07) fades in as sky visibility
  drops, the same day and night, so a cave's walls read faintly without a torch.
- **Fog** fades into the horizon colour at the edge of the view. Output is linear light into the HDR
  scene target; the colour grade pass tonemaps it into the window ([RENDERING_GRADE.md](RENDERING_GRADE.md)).

## Collision & movement (`bq/physics/`)

`VoxelCollision` answers AABB-vs-voxel queries using the exact shape height fields
(`overlapsSolid`, `highestSurface`, `raycast`).

`stepCharacter(state, input, dt, world)` is a pure fixed-step function, so the Stage 2 server can run
it authoritatively and the client can replay it for prediction. The character is a 0.6 × 1.8 × 0.6 m
AABB:

- **Movement:** axis-separated, in sub-steps of at most 0.1 m, with gravity and jumping.
- **Auto-step ≤ 0.51 m:** quarter and half partials are walked up; a 0.75 m step needs a jump.
- **Ramps:** continuous, so they are walked up and down with ground snapping.
- **Ramp / corner from the side:** if the face toward the walker has a low edge, the character
  climbs on. A ramp's full-height back is still a wall.
- **Swimming and wading:** more than half under water, the character swims (drag instead of
  gravity, Space up, Ctrl down); less, it wades more slowly ([WATER.md](WATER.md#swimming)).
- **Climbing:** holding Space at a `climbable` wall grabs it; W/S/A/D move on it with no gravity,
  and climbing past the top pulls the character up onto it. It costs stamina
  ([CLIMBING.md](CLIMBING.md)).
- **Fly:** a debug noclip mode.

The client runs it at 60 Hz with render interpolation.

## Performance (Stage 1 measurements)

`scripts/bench_client.ps1` (`Client --bench N`) waits for the world to stream in, then flies a route
over POIs at 22 m/s with vsync off. Results on the dev machine are in
[stages/STAGE_1.md](stages/STAGE_1.md).
