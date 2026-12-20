# POI stamps

Hand-built structures (camps, ruins, shrines, outposts, villages and dungeon entrances)
placed into the procedural world. Dungeon rooms (`dungeon_room`, [DUNGEONS.md](DUNGEONS.md)) and
town parts (`town_part`, [below](#town-parts)) are stamps too, but they are only placed as pieces
of a dungeon or a town. Code: `bq/worldgen/StampLibrary`, `StampPlacer`, `WorldGenerator`.
**Building a stamp** in the Stamp Builder, every setting and marker, and testing it in game are
in [ART_GUIDE.md, section 3](ART_GUIDE.md#3-poi-stamps), with the wolf den as the worked example.
This page covers the file format, placement and blending.

## Files

`assets/stamps/<id>/<id>.stamp.json`: metadata plus the voxel body written as **text layers**
(ADR-0008). Build stamps in the Editor's **Stamp Builder** ([TOOLS_EDITOR.md](TOOLS_EDITOR.md)),
which writes this format; hand edits still work. A stamp over **32,768 cells** saves its body as
`body_file` and a binary `<id>.bqstamp` next to the JSON instead of layers.

```json
{
  "id": "shrine", "type": "shrine",
  "size": [11, 6, 11],                 // x, y (layers), z
  "anchor": [5, 1, 5],                 // anchor.y = the layer that sits at ground level
  "blend": { "foundation_depth": 3, "leveling_radius": 4, "use_ramps": true,
             "foundation_block": "stone_bricks" },
  "placement": { "biomes": ["plains", "desert"], "weight": 2, "max_slope": 3 },
  "markers": [ { "type": "npc_anchor", "pos": [5, 4, 6], "tag": "shrine_keeper" } ],
  "palette": {
    ".": "air",                                   // carve: replaces terrain with air
    "B": "stone_bricks",                          // full block
    "H": { "block": "stone_bricks", "shape": "partial", "height": 2 },   // 50 % slab
    "e": { "block": "stone_bricks", "shape": "ramp",  "orient": "E" },   // rises toward east
    "a": { "block": "stone_bricks", "shape": "outer", "orient": "E" },
    "t": "torch"
  },
  "layers": [
    [ "           ", " BBBBBBBBB ", "..." ],      // layer 0 (bottom); rows are z (north first)
    [ "t....t....t", ".HHHHHHHHH.", "..." ]       // characters are x (west first)
  ]
}
```

### Palette rules

- **Plain values:** a palette value is `"air"`, `"keep"`, a block name (a full block), or an object
  `{block, shape, height, orient}`.
- **Shapes:**
  - `full`
  - `partial`, which takes `height` in quarters (1–4)
  - `ramp`
  - `inner` (corner ramp, high on two sides)
  - `outer` (corner ramp, one high corner)
- **`orient`** is the direction the shape rises toward, and defaults to `N`. Inner corners rise
  toward `orient` and the next side clockwise (`N` = north + east); outer corners have that corner
  high (`N` = the NE corner). See [WORLD_ENGINE.md](WORLD_ENGINE.md#shapes-bqworldvoxelshapesh).
- **Space** always means **keep terrain**: the generator leaves that cell untouched. Use `.` → `"air"`
  to carve interiors.
- **Validation:** every row must be exactly `size.x` characters, each layer `size.z` rows, and there
  must be `size.y` layers. Errors name the stamp, layer, row and character. Blocks must allow the
  shape (`allow_partial` / `allow_ramp`).

### Binary body

A stamp can instead name `"body_file": "<id>.bqstamp"`: a BQST binary body (see
[SCHEMAS.md](SCHEMAS.md)). The Stamp Builder writes it for stamps over 32,768 cells. In a body, "keep" is
the sentinel voxel `kStampKeepVoxel` (material 4095, shape Empty).

### Markers

Markers are gameplay anchors: `mob_spawn`, `loot_chest`, `npc_anchor`, `crafting_station`,
`custom`, `interactive` (Stage 5). `pos` is a local voxel inside `size`. Placed
markers are transformed (rotated + translated) to world positions with `PlacedStamp::markers()`.
Stage 1 lists them in the client's F3 Debug window ("Points of interest → Markers"). Since Stage 6A an
`npc_anchor` whose `tag` is a vendor id (`assets/data/vendors`) gets that merchant standing on it
(SOCIAL.md).

What the markers do:

| Marker | Effect |
|---|---|
| `mob_spawn` | Stage 5: its `tag` names a spawn table (`assets/data/spawns`). The POI's creatures form one aggro group (AI_AND_NAVIGATION.md) |
| `loot_chest` | becomes a chest block (Stage 3) |
| `crafting_station` | a tag naming a station block places it (Stage 3) |
| `interactive` | Stage 5: levers and similar props scripts find by tag (`bq.markers`). A `lever…` tag places a lever in dungeon rooms |
| `custom` | free-form tags for scripts (`return` on dungeon entrances; dungeon rooms: `spawn`, `pillar_N`, `reward`) |

### Zones

Zones (`zones[]`) are 3D voxel volumes `{ "type", "min": [x, y, z], "max": [x, y, z], "tag" }` (inclusive local voxel bounds inside `size`), transformed into world space with `PlacedStamp::zones()`:
- `dungeon_entry`: `tag` names a dungeon id. Standing inside the waiting room joins the entry group countdown (DUNGEONS.md).
- `dungeon_exit`: inside a `dungeon_room`. Active immediately when `tag` is empty, or once the boss is defeated when `tag` is `"cleared"`; standing inside runs a per-player exit countdown.
- `trigger`: requires a non-empty `tag`. Emits `OnTriggerEnter` and `OnTriggerExit` events to server scripts with `{tag, entity, kind, stamp, x, y, z, instance}` (`kind` is `"player"` or `"mob"`) whenever a living player or mob enters or exits the volume.
- `custom`: free-form named volume.

**Dungeon rooms.** Stamps with `"type": "dungeon_room"` and a `room` object (role, doorways) live in
`assets/stamps/dungeon/`. They are never placed in the overworld and don't count toward the
placer's margin. See DUNGEONS.md.

## Placement

- **Regions:** the world is split into `poi_region_size` (128 m) square regions, each with at most
  one POI.
- **Choice:** for each region, `hash(seed, rx, rz)` decides:
  1. whether it tries a POI at all (`poi_density` × the centre biome's `stamp_density`);
  2. which stamp, weighted by `placement.weight` (× the centre biome's `stamp_weights`) among the stamps allowed in the biome at the
     region centre (`placement.biomes`, empty = any);
  3. its rotation: 0/90/180/270°, which rotates ramp/corner orientations and markers with it;
  4. up to 8 candidate positions inside the region's **inner area**.
- **Inner area:** the region shrunk by the largest stamp half-extent + leveling radius + 2.
- **Candidate test:** the first candidate passes if
  - the biome at its centre is allowed, and
  - the natural terrain range over the footprint is ≤ `max_slope` metres. This rejects cliff edges.
- **Ground height:** the average terrain height over the footprint, rounded.
- **No overlaps by construction:** one POI per region, and every footprint plus its blend band stays
  inside its own region's inner area.
- **Order-independent:** placement never depends on which chunk asked first. Results are cached
  (thread-safe).

Tests (`test_stamps.cpp`) check the following:
- Placement is deterministic regardless of query order.
- There are no overlaps and no slope violations over 4 × 4 km.
- Terrain under a POI is levelled, and blends smoothly at the edge.
- Stamp voxels and foundations appear in generated chunks, rotated correctly.
- All four shipped stamps load and appear near spawn.

## Terrain blending

- **Levelling:** inside the footprint the terrain height is exactly the ground height. Across
  `leveling_radius` it smoothsteps back to the natural terrain. This happens in the height function
  itself, so the band gets partial blocks and ramps like any other slope (`use_ramps: false` keeps
  it to steps).
- **Foundation skirt:** below the stamp's bottom layer, every column whose bottom voxel is a cube
  block is filled downward for `foundation_depth` blocks. The fill uses `foundation_block`, or that
  column's own bottom block. On a cut slope this shows a cobblestone or brick base instead of a
  floating edge.
- **Clear space:** caves and trees stay out of the footprint plus 3 m.

## Town parts

A stamp of type `town_part` is a piece of a town ([TOWNS.md](TOWNS.md)): a house, a market stall,
a length of wall, an underground hall. It is never placed on its own; a town's layout script
places it. Its `town` block says what scripts may look it up by:

```json
{
  "id": "smithy", "type": "town_part", "size": [13, 11, 11], "anchor": [6, 1, 5],
  "town": { "district": "crafting", "tags": ["smith", "trainer"], "biomes": [], "underground": false },
  "blend": { "foundation_depth": 3, "leveling_radius": 2, "foundation_block": "cobblestone" },
  "placement": { "max_slope": 5 },
  "...": "palette, layers and markers as usual"
}
```

- `district` (required): `house`, `temple`, `market`, `crafting`, `farm`, `guild`, `guard`, `wall`,
  `civic`, `connector`, or any name a script uses.
- `tags`: free words scripts filter by (`ctx.parts{tag = "row"}`).
- `biomes`: the town biomes the part suits (empty = any). Themes re-skin parts per biome too.
- `underground`: carved into rock, placed at the script's height with no levelling and no
  foundation skirt.
- `placement.max_slope` is the default slope limit; `weight` and `biomes` under `placement` are
  not used.

Blending works as for any stamp, part by part: a town levels the ground under each part and blends
between their bands. The 44 shipped parts live in `assets/stamps/towns/` and are generated by
`code/tools/stampgen/town_parts.py`.

## Shipped stamps

| Stamp | Type | Shows off |
|---|---|---|
| `camp_small` | camp | thatch A-frame tents (stacked ramps), campfire light, half-height bench, gravel ring |
| `ruined_tower` | ruin | mossy walls of uneven height, partial broken tops, an interior ramp stair onto the wall walk, torches |
| `shrine` | shrine | stepped platform of 50% slabs, ramp ring with outer corners, torch circle, glowing crystal |
| `outpost` | outpost | plank house with a thatch hip roof (ramps + outer corners), lantern, sunken fire pit lined with ramps + inner corners |
| `crypt_entrance` (Stage 5) | dungeon_entrance | ruined mausoleum with a broken slab roof, a vestibule guarded by skeletons and an inner waiting chamber (`dungeon_entry` zone) into the crypt |
| `stronghold_entrance` (Stage 15) | dungeon_entrance | the crypt entrance's shape as a log-and-stone gatehouse in plains, forest and hills, bandits at the door and a waiting chamber into the Bandit Stronghold |
| `barrow_entrance` (Stage 15) | dungeon_entrance | the crypt entrance's shape as a slate tomb in snow and mountains, into the Frozen Barrow |
| `depths_entrance` (Stage 15) | dungeon_entrance | the crypt entrance's shape as a basalt mine head in mountains and hills, into the Dwarven Depths |
| `wolf_den` (Stage 8) | camp | the guides' worked example: a slate and stone mound in forests, ramps rounding its top, a 3 × 2 entrance, wolves and a chest inside |

## Viewing them

- `Client --spawn-stamp <id>` spawns next to the nearest POI of that stamp (offline; it logs the
  POI's position, which `--spawn x,z` can use on a server run with `--allow-debug-spawn`).
- `--spawn-poi N` spawns at the N-th nearest POI (offline).
- Offline, **P / O** jump to the next/previous POI.
- `scripts/world_preview.ps1` shows where they all landed.
