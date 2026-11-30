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

`Voxel::topHeight()` gives the walkable surface height (0.25–1.0 m). A `static_assert` pins the
used-bit count, so changing the layout forces a format-version bump.

## Chunk (`schema/Chunk.h`): 32 × 32 × 32, magic `BQCH` v1

Index = `x + z*32 + y*1024` (y-major, so horizontal slices are contiguous).

```
"BQCH" u16 version u16 flags i32 cx i32 cy i32 cz u8 compression
compression 0 (raw): u32 voxel[32768]
compression 1 (RLE): u32 runCount, run[runCount] { u16 length-1, u32 voxelBits }
```

RLE is the default. A uniform chunk is about 30 bytes, against 128 KB raw. The same blob is used for
network chunk streaming (Stage 2) and region files (Stage 6). Region files wrap chunk blobs. They
don't define a new voxel layout.

## Stamp (`schema/Stamp.h`), draft

`assets/stamps/<id>/<id>.stamp.json`:

```json
{
  "id": "camp_small", "type": "camp",
  "size": [9, 6, 9], "anchor": [4, 1, 4],
  "blend": { "foundation_depth": 3, "leveling_radius": 2, "use_ramps": true },
  "markers": [ { "type": "loot_chest", "pos": [4, 1, 2], "tag": "loot_camp_t1" } ]
}
```

- `type`: camp, ruin, shrine, outpost, village, dungeon_entrance
- `anchor`: the local voxel that sits on the terrain surface
- `marker.type`: `mob_spawn`, `loot_chest`, `npc_anchor`, `crafting_station`, `dungeon_portal`, `custom`

`<id>.bqstamp` voxel body: `"BQST" u16 version u16 flags i32 sx i32 sy i32 sz u32 voxel[sx*sy*sz]`
(index `x + z*sx + y*sx*sz`). Stage 1 adds placement and blending. Stage 7 adds the Stamp Builder,
which writes these files.

## ECS components (`schema/Entity.h`)

`Transform { vec3 position; quat rotation }`, `NetReplicated { NetId }`, `PlayerTag { clientId }`.
`NetId` is a server-assigned network-stable id. Never send `entt::entity` over the wire.

## JSON definitions (`schema/Definitions.h`)

**`data/game.json`**: `name`, `protocol_version`, `default_port` (27015), `max_players` (128),
`tick_rate` (20), `world_seed`.

**`data/blocks/*.json`**: `{ "blocks": [ { "id", "name", "solid", "allow_partial", "allow_ramp", "debug_color" } ] }`.
`id` must fit in 12 bits. Duplicate ids or names are errors.

**`data/items/*.json`**: `{ "items": [ { "id", "name", "slot", "tier", "stats": {k: number}, "parts": [ids], "script" } ] }`.
`slot` is one of: none, weapon, offhand, helm, chest, legs, boots, ring, amulet (draft list; the spec
marks slots TBD). `parts` lists component items, which is the basis for Stage 3 modular crafting.

All parsers return errors instead of throwing. `loadGameContent()` refuses to start on any invalid
file, then hashes every file under `assets:/data` into the **content hash**.
