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
network chunk streaming (Stage 2) and region files (Stage 6A). Region files wrap chunk blobs and
don't define a new voxel layout: see PERSISTENCE.md for the `.bqr` format.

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

## Model (`model/Model.h`): `.bqmodel`, magic `BQMD` v1 (Stage 7)

Little-endian; written by the Editor, read by the client. Full description in
[MODELS_AND_ANIMATION.md](MODELS_AND_ANIMATION.md).

```
"BQMD" u16 version u16 flags
u16 textureCount { str id }                      textures/models/<id>.png
u16 nodeCount { str name, i32 parent, vec3 position, quat rotation (x,y,z,w), vec3 scale,
                u8 primitive, vec3 size, vec3 offset, u8 segments, u8 slot,
                u32 faceColor[6], { i16 texture, u8 rotation, vec4 uv }[6] }
u16 socketCount { str name, i32 node, vec3 position, quat rotation }
u16 setCount { str name, u16 count { u16 node } }
u32 slotColors[5], vec3 boundsMin, vec3 boundsMax
```

`str` is a u16 length plus bytes. Nodes are parent-first (`parent` < own index, or -1).
Primitives: 0 none, 1 box, 2 wedge, 3 cylinder, 4 sphere, 5 plane. Slots: 0 fixed, 1 skin,
2 primary, 3 accent, 4 material. Faces: +X, -X, +Y, -Y, +Z, -Z. Colours are `0xRRGGBBAA`.

## Animation clip (`model/Animation.h`): `.bqanim`, magic `BQAN` v1 (Stage 7)

```
"BQAN" u16 version u16 flags (bit 0 = loop)
str name, f32 length
u16 nodeCount { str name }                       the node names tracks refer to
u16 trackCount { u16 node, u8 channel, u32 keyCount { f32 time, u8 ease, f32 x, y, z [, w] } }
u16 eventCount { f32 time, str name, str tag }
```

Channels: 0 position, 1 rotation (4 floats, a quaternion), 2 scale. Easing: 0 step, 1 linear,
2 ease in/out, 3 cubic. Keys are strictly increasing in time and within the clip.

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

`player_model` (Stage 7): the model every player is drawn with (`assets/models/<id>.bqmodel`,
default `humanoid`); loading refuses one that is missing.

`player_stats` (Stage 3): base stats before gear. Defaults: `move_speed` 1, `jump_power` 1,
`gather_speed` 1, `light_radius` 0, `max_health` 100, `damage` 1, `armor` 0, `attack_speed` 1.

**`data/blocks/*.json`**: `{ "blocks": [ ... ] }`

| Field | Default | Meaning |
|---|---|---|
| `id` | required | 0–4094 (0 = air, 4095 reserved) |
| `name` | required | unique; referenced by biomes and stamps |
| `solid` | true | collides with characters |
| `render` | `cube` (`none` for id 0) | `cube` (uses shape bits, hides neighbour faces), `post` (small centred prop), `cross` (two crossed textured quads, for plants), `none` |
| `post_size` | `[0.2, 0.7]` | width, height in metres for `post` blocks |
| `allow_partial`, `allow_ramp` | true | which shapes generation and stamps may use |
| `debug_color` | magenta | `"#RRGGBB"` (or a 0xRRGGBBAA number) until textures exist |
| `tint_noise` | 0.08 | per-voxel brightness variation, 0–0.5 |
| `light` | none | `{ "color": [r,g,b], "radius": m (≤ 32), "intensity", "flicker": 0–1 }` makes it a point light |
| `textures` | none | face key → texture id (`all`, `sides`, `top`, `bottom`, `east`/`west`/`south`/`north`, `slope`); see [TEXTURES.md](TEXTURES.md) |
| `replaceable` | false | decoration (must be non-solid): raycasts pass through it and props may be placed over it |
| `gather` | none | node: `{ "drops": [{ "item", "min", "max", "chance" }], "seconds", "tool", "tool_required", "depleted", "regrow_seconds" }` |
| `loot` | none | container: `{ "table", "opened", "refill_seconds" }` |

Duplicate ids or names and out-of-range values are errors.

**`data/worldgen/world.json`, `data/worldgen/biomes.json`**: see [WORLDGEN.md](WORLDGEN.md#data-files-assetsdataworldgen).

**`data/worldgen/features.json`** (Stage 3): `loot_chest_block` (placed at stamp `loot_chest`
markers) and `features`: `{ "name", "block", "placement": ground | replace_surface | embedded |
cave_floor, "on": [blocks], "biomes": [names, empty = all], "density": 0–1, "depth" }`. Stamp
`crafting_station` markers whose tag names a block place that block. See [WORLDGEN.md](WORLDGEN.md#resource-features-stage-3).

**`data/items/*.json`, `data/loot/*.json`** (Stage 3): materials, parts, gear templates, stackable
items, affixes, recipes and loot tables. Field reference and examples:
[ITEMS_AND_CRAFTING.md](ITEMS_AND_CRAFTING.md). Equipment slots: weapon, offhand, helm, chest,
legs, boots, ring (×2), amulet.

All parsers return errors instead of throwing. `loadGameContent()` refuses to start on any invalid
file, then hashes every file under `assets:/data` and `assets:/stamps` into the **content hash**.
