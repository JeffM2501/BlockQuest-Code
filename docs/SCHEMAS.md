# Data schemas

Every binary format starts with a 4-byte magic + `u16` version + `u16` flags, and is little-endian
via `BinaryWriter`/`BinaryReader` (`src/shared/bq/core/BinaryIO.h`), which bounds-check every read.
Bump the version whenever a layout changes.

## Voxel (`schema/Voxel.h`), 32 bits

| Bits | Field | Values |
|---|---|---|
| 0–11 | material id | 0–4095. 0 = air. Defined in `data/blocks/*.json` |
| 12–14 | shape | 0 Empty, 1 Full, 2 Partial, 3 Ramp, 4 InnerCorner, 5 OuterCorner |
| 15–16 | height level | 0 = 25%, 1 = 50%, 2 = 75%, 3 = 100% (Partial blocks) |
| 17–18 | orientation | 0 N, 1 E, 2 S, 3 W (ramps / corners) |
| 19–31 | reserved | future: flags, light, damage. Must be 0 |

Material **4095** is reserved: in stamp bodies, material 4095 with shape Empty means "keep terrain"
(`kStampKeepVoxel`). Shape geometry (corner heights, rotation, culling) is documented in
[WORLD_ENGINE.md](WORLD_ENGINE.md#shapes-bqworldvoxelshapesh).

`Voxel::topHeight()` gives the walkable surface height (0.25–1.0 m). A `static_assert` pins the
used-bit count, so changing the layout forces a format-version bump.

## Chunk (`schema/Chunk.h`): 32 × 32 × 32, magic `BQCH` v1

Index = `x + z*32 + y*1024` (y-major, so horizontal slices are contiguous).

```
"BQCH" u16 version u16 flags i32 cx i32 cy i32 cz u8 compression
compression 0 (raw): u32 voxel[32768]
compression 1 (RLE): u32 runCount, run[runCount] { u16 length-1, u32 voxelBits }
```

RLE is the default. A uniform chunk is about 30 bytes, against 128 KB raw. In memory, `Chunk` stores
uniform / 8-bit palette / raw forms (see [WORLD_ENGINE.md](WORLD_ENGINE.md#chunk-storage)); this
doesn't affect the format. The same blob is used for
network chunk streaming (Stage 2) and region files (Stage 6). Region files wrap chunk blobs. They
don't define a new voxel layout.

## Stamp (`schema/Stamp.h`)

`assets/stamps/<id>/<id>.stamp.json` holds the metadata and (until Stage 7) the body as text layers.
The full authoring reference is [STAMPS.md](STAMPS.md).

| Field | Meaning |
|---|---|
| `id`, `type` | type: camp, ruin, shrine, outpost, village, dungeon_entrance |
| `size` `[x, y, z]`, `anchor` `[x, y, z]` | bounds; `anchor.y` is the layer that sits at ground level |
| `blend` | `foundation_depth`, `leveling_radius` (0–16), `use_ramps`, `foundation_block` |
| `placement` | `biomes` (empty = any), `weight`, `max_slope` (metres across the footprint) |
| `markers[]` | `{type, pos, tag}`; type: `mob_spawn`, `loot_chest`, `npc_anchor`, `crafting_station`, `dungeon_portal`, `custom` |
| `palette`, `layers` | text-layer body (ADR-0008) |
| `body_file` | optional binary `.bqstamp` body instead of layers |

`<id>.bqstamp` voxel body: `"BQST" u16 version u16 flags i32 sx i32 sy i32 sz u32 voxel[sx*sy*sz]`
(index `x + z*sx + y*sx*sz`). `kStampKeepVoxel` cells leave the terrain untouched.

## ECS components (`schema/Entity.h`)

`Transform { vec3 position; quat rotation }`, `NetReplicated { NetId }`, `PlayerTag { clientId }`.
`NetId` is a server-assigned network-stable id. Never send `entt::entity` over the wire.

## JSON definitions (`schema/Definitions.h`)

**`data/game.json`**: `name`, `protocol_version`, `default_port` (27015), `max_players` (128),
`tick_rate` (20), `world_seed`, plus:

| `network` field | Default | Meaning |
|---|---|---|
| `aoi_radius` | 128 | metres; players see entities within this (16–512) |
| `snapshot_budget_bytes` | 1100 | entity-update bytes per client per tick |
| `stream_radius_max` | 12 | cap on the chunk columns streamed around a player (2–24) |
| `sim_radius` | 2 | columns the server keeps loaded and hashes around each player (1–6) |
| `stream_budget_bytes` | 4096 | chunk-stream bytes per client per tick |
| `audit_interval_seconds` | 1.0 | per client, re-hash one random streamed column |
| `spawn_radius` | 6 | metres; players spawn spread around world spawn |

`load_test`: `tick_avg_ms` (10), `tick_p99_ms` (25), `down_kbps` (32), `up_kbps` (4),
`client_frame_p99_ms` (16.7), the pass/fail targets of `scripts/run_load_test.ps1`.

**`data/blocks/*.json`**: `{ "blocks": [ ... ] }`

| Field | Default | Meaning |
|---|---|---|
| `id` | required | 0–4094 (0 = air, 4095 reserved) |
| `name` | required | unique; referenced by biomes and stamps |
| `solid` | true | collides with characters |
| `render` | `cube` (`none` for id 0) | `cube` (uses shape bits, hides neighbour faces), `post` (small centred prop), `none` |
| `post_size` | `[0.2, 0.7]` | width, height in metres for `post` blocks |
| `allow_partial`, `allow_ramp` | true | which shapes generation and stamps may use |
| `debug_color` | magenta | `"#RRGGBB"` (or a 0xRRGGBBAA number) until textures exist |
| `tint_noise` | 0.08 | per-voxel brightness variation, 0–0.5 |
| `light` | none | `{ "color": [r,g,b], "radius": m (≤ 32), "intensity", "flicker": 0–1 }` makes it a point light |

Duplicate ids or names and out-of-range values are errors.

**`data/worldgen/world.json`, `data/worldgen/biomes.json`**: see [WORLDGEN.md](WORLDGEN.md#data-files-assetsdataworldgen).

**`data/items/*.json`**: `{ "items": [ { "id", "name", "slot", "tier", "stats": {k: number}, "parts": [ids], "script" } ] }`.
`slot` is one of: none, weapon, offhand, helm, chest, legs, boots, ring, amulet (draft list; the spec
marks slots TBD). `parts` lists component items, which is the basis for Stage 3 modular crafting.

All parsers return errors instead of throwing. `loadGameContent()` refuses to start on any invalid
file, then hashes every file under `assets:/data` and `assets:/stamps` into the **content hash**.
