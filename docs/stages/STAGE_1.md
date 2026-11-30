# Stage 1: Voxel World Engine, Procedural Gen & POI Stamps

**Status:** complete on Windows (D3D12 and Vulkan). Linux still builds only Server and Tests, and is
still unverified locally. Date: 2026-11-30.

## Scope delivered

- **Voxel shapes** (`bq/world/VoxelShapes`): full, 4-level partial, ramps, inner and outer corner
  ramps. They use one corner-height model shared by meshing, collision and movement, with exact
  face-culling rules.
- **Chunks:** compact in-memory storage (uniform / 8-bit palette / raw). Columns load around the
  player on worker threads and unload with hysteresis.
- **Meshing:**
  - greedy full-cube faces, plus templates for partial, ramp and corner shapes, and post props;
  - per-vertex AO, and per-face sky visibility baked from column tops;
  - an 8-byte vertex.
- **Rendering:**
  - SDL_GPU with reversed-Z depth, a sky pass, frustum culling and front-to-back draws;
  - meshes sub-allocated from 32 MB arena pages, uploaded through a persistent staging buffer;
  - the material palette and up to 64 point lights in storage buffers.
- **Lighting:** directional sun + hemisphere ambient, gated by sky visibility; baked AO; point
  lights from emissive blocks (torch, lantern, campfire, crystal) with flicker; fog; ACES.
  There is no flood fill and no shadow map (ADR-0007).
- **Deterministic generation:**
  - our own noise, with golden tests (ADR-0006);
  - 6 data-driven biomes with blended shape parameters;
  - surface shaping with 0.25 m partials on gentle slopes, ramps and corners on moderate ones, and
    step helpers that split 1 m rises;
  - spaghetti caves, and trees that cross chunk borders.
- **Stamps:**
  - JSON text-layer authoring with a strictly validated palette (ADR-0008);
  - region-based deterministic placement with biome, slope and weight rules, rotation, and no
    overlaps by construction;
  - heightmap levelling and blend bands, foundation skirts, and markers transformed to world space.
  - Four stamps ship: `camp_small`, `ruined_tower`, `shrine`, `outpost`.
- **Movement:** a pure fixed-step character controller with gravity, jump, auto-step ≤ 0.5 m,
  continuous ramps, climbing onto ramps from the side, ground snapping, and fly/noclip.
- **Client:**
  - first-person camera, mouse look and debug overlay (stats, block under the crosshair, nearest
    POI and markers, settings);
  - POI teleport (P / O), the server's seed adopted on connect, and a `--bench` mode.
- **Server:** builds the generator from the seed, logs the POI digest, and writes a
  `--gen-preview` world map (PNG).
- **Content hash:** now covers `assets:/stamps`. Protocol version 2.
- **Scripts:** `world_preview.ps1`, `bench_client.ps1`. `clean_cache.ps1` now tolerates files that
  Visual Studio has locked, and `run_multi_client.ps1` bots no longer grab the mouse.
- **Docs:** WORLD_ENGINE, WORLDGEN, STAMPS, and ADR-0006/7/8. SCHEMAS, SHADERS, BUILD,
  ARCHITECTURE, NETWORK_PROTOCOL and ADR-0005 are updated.

## Definition of Done: evidence

| DoD item | Result |
|---|---|
| Player can roam a procedurally generated voxel world | Walk/fly with collision. The world streams in around the player: 441–617 columns at radius 12, settling in about 1.4 s. Seed 1337 by default, or the server's seed when connected (client and server POI digests match, e.g. `fc494e5f072cacb3` for seed 4242) |
| Reliably spawns multiple predefined POI stamps | 155 POIs within 1 km of spawn for seed 1337, with every one of the 4 stamps present (`world_preview.ps1`). Tests: no overlaps or slope violations over 4 × 4 km, placement independent of query order, every shipped stamp appears near spawn |
| Stamps use full, partial-height and ramp blocks | All four. Tents are stacked thatch ramps. The tower has partial broken tops and a ramp stair. The shrine has 50% slab steps, a ramp ring and outer corners. The outpost has a hip roof (ramps + outer corners) and a fire pit (ramps + inner corners). A test asserts every stamp has non-full shapes |
| Blended into the terrain | Terrain inside the footprint is levelled to the ground height and smoothstepped across a 4 m band (partials and ramps form there). Foundation skirts go under cut edges. Caves and trees keep clear. Tests check levelling and edge continuity |
| Sun + AO + point lighting | Day: directional sun with visible AO in corners. Night (`--sun -0.2`): the shrine's torch circle and crystal light the slabs while the surroundings go dark. Caves (`--spawn-cave`) are dark apart from faint ambient |
| 60+ FPS | See below: **0 frames over 16.7 ms** in 60 s runs on D3D12 and Vulkan while streaming terrain at 22 m/s |
| Smooth traversal without constant jumping | `test_worldgen`: a character with no jump input covers **99.6%** of 8 straight 112 m walks on gentle terrain (117 auto step-ups), and 99.6% on the test world's ridged hills at the current seed. Real cliffs (> 1.5 m) are meant to block |
| `Tests` passes | **65 test cases, 54,110 assertions** pass in Debug, Dev and Release. New: voxel shapes, collision + controller, noise goldens + determinism, slope shaping, stamps, mesher, walking across generated terrain |

### Benchmark (`scripts\bench_client.ps1 -Seconds 60`, Release, 1280 × 720, view radius 12, vsync off)

Each run waits for the world to settle, then flies a 10-POI route at 22 m/s, streaming new
columns the whole time.

| Driver | Avg | p50 | p95 | p99 | Max | Frames > 16.7 ms |
|---|---|---|---|---|---|---|
| D3D12 | 0.69 ms (1458 FPS) | 0.66 | 0.89 | 1.00 | 12.75 | 0 / 87,494 |
| Vulkan | 0.80 ms (1252 FPS) | 0.77 | 1.02 | 1.16 | 11.08 | 0 / 75,149 |
| D3D12, 1920 × 1080, radius 20 | 1.56 ms (641 FPS) | 1.52 | 1.87 | 2.23 | 7.28 | 0 / 19,239 |

End state at radius 12: ~2,070 chunk meshes, ~480 drawn after culling, 1.5 M triangles, 180 MB of
GPU meshes, 73 MB of voxels.

**Hitch fix along the way.** The first version created two GPU buffers per chunk and showed 57
frames over 16.7 ms. A per-section timer (`--log debug` prints a breakdown of any frame over 25 ms)
showed 24 mesh uploads taking 23 ms. The mesh arena and persistent staging buffer removed every
frame over 16.7 ms.

### Other checks

- **Clean cache:** emptied `cache/` (except the `.vs` index Visual Studio held open). `setup.ps1`
  re-downloaded DXC and compiled the shaders; Debug, Dev and Release build with zero warnings in our
  code, and the tests pass.
- **Multi-client:** `run_multi_client.ps1 -Count 3 -Seconds 12` gives 3 handshakes and 3 clean
  disconnects. All clients log the same POI digest.
- **Determinism:** noise goldens and the full-chunk golden hash are identical in Debug (unoptimised)
  and Release.

## Bugs found and fixed during the stage

- **D3D12 magenta world.** SDL_GPU binds storage buffers as raw views on D3D12, so
  `StructuredBuffer` indexing read material 0 everywhere (Vulkan was fine). The shaders now use
  `ByteAddressBuffer`; see SHADERS.md.
- **Stuck walkers on hills.** Added step helpers (generation) and climbing onto ramps from the
  side (controller), which took coverage from 42% to more than 95% on gentle terrain.
- **Straight seams in mountain shading.** Caused by axis-aligned noise gradients; they are now
  rotated 22.5°.
- **World never "settling" in bench warm-up.** Rim columns can't mesh without their neighbours, so
  only columns with a loaded neighbourhood are required.

## Known gaps / carried forward

- **Linux:** the new Shared code is portable, and FMA contraction is disabled for GCC/Clang, but it
  has never been compiled or golden-tested on Linux. A CI job is still pending a GitHub remote.
- **Server-authoritative chunk streaming** is Stage 2. Today the client generates locally from the
  server's seed.
- **Shadows:** no sun shadows (ADR-0007). At most 64 point lights per frame, the nearest.
- **Content not yet in the engine:**
  - No water or fluids.
  - No textures: blocks use colour + noise.
  - Leaves are opaque.
- **Columns at the very rim** of the view circle aren't meshed. They need neighbours outside the
  radius, which fog hides.
- **Stamp bodies cook from JSON at load** (~1 ms each). The Stage 6 cooker should write `.bqstamp`
  into Release packs.
- **Still TBD in the spec:** equipment slots and specialisation trees (unchanged from Stage 0).
