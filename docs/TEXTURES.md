# Block textures: the atlas

Block textures are PNG files packed into one atlas at runtime. Meshes never store atlas
coordinates (ADR-0012), so textures can change while the game runs without remeshing.

**Painting a texture and giving it to a block** (the rules, the face keys, the slate example) is
in [ART_GUIDE.md, section 2](ART_GUIDE.md#2-block-textures). This page covers how the game loads
and draws them.

## Files and ids

- Put **64×64 RGBA PNGs** under `assets/textures/blocks/`. Subfolders are fine.
- A texture's **id** is its path under that folder without `.png`: `grass_top`,
  `plants/dandelion`.
- Other sizes are skipped with a warning (the 16×32 tall plants are skipped today). Faces that
  use a missing or skipped texture show the **magenta/black checker** (tile 0).

## Variants

Any texture can have **variants**: `<id>~2.png`, `<id>~3.png`, ... in the same folder, up to 16
in all (`<id>` itself is the first). Blocks keep naming `<id>`; the game picks one variant per
block cell from a hash of its position, so a field of grass or a cliff of stone doesn't repeat one
tile. Variants run to the first gap: with `~2` and `~4` but no `~3`, only `~2` is used.

- Paint them by hand like any texture, or derive them:
  `python code/tools/texvariants/make_variants.py` makes the shipped set (stone, dirt, grass, sand,
  gravel, snow, cobblestone, mud, limestone, granite, basalt, farmland) from the base tiles with
  a symmetry the texture allows, a wrap-around shift and a light pixel reshuffle. Pass
  `id:symmetry:count` (symmetry `any`, `flip` for textures with a horizontal grain, `sides` for
  ones with a top edge, `fixed`) for others.
- Derived files carry a `bq-variant` PNG text chunk. The script overwrites only those, and
  `--clean` deletes only those, so a hand-painted `~N` is never touched. Re-run it after changing
  a base texture.
- Each variant is one more tile in the atlas.

## Mapping textures to blocks

A block definition's `textures` object maps face keys to ids. The most specific key wins:

| Key | Faces |
|---|---|
| `all` | every face |
| `sides` | east, west, south, north |
| `top` | top, and the sloped face of ramps |
| `bottom` | bottom |
| `east`, `west`, `south`, `north` | one side |
| `slope` | ramp / corner slopes only |

```json
{ "id": 3, "name": "grass", "debug_color": "#5E9A3A",
  "textures": { "top": "grass_top", "sides": "grass_side", "bottom": "dirt" } }
```

Blocks without textures keep `debug_color` and `tint_noise`. `render: "cross"` blocks (plants)
use their texture on two crossed quads with alpha cutout.

## The atlas

- Each tile gets a 128 px slot: the 64 px tile plus a 32 px gutter on every side (wrapped for
  opaque seamless tiles, clamped for transparent-border cutouts), so linear filtering and mip
  levels don't bleed between neighbours.
- Tiles are sorted by id, so the layout is reproducible.
- The atlas is the smallest power-of-two square that fits, up to the device limit (8192, holding up
  to 4096 tiles). Too many tiles is an error, not a silent drop.
- 6 mip levels (64 → 2 px per tile), alpha-weighted box-filtered.
- Sampling: trilinear filtering with 8× anisotropy for smooth painterly detail up close and far away.
- A lookup buffer maps `material × 8 + face` to `{u0, v0, scale, flags}`.
  Faces: east 0, west 1, top 2, bottom 3, south 4, north 5, slope 6, cross 7.
- `flags` is an integer held in a float: bit 0 textured, bit 1 cutout, bits 2–5 the variant
  count − 1, bits 6 and up the index of the face's first extra variant entry. Those entries follow
  the `material × 8` table, one per extra variant (`~2` first), and carry only bits 0–1. Water's
  shader reads only bits 0–1, so water never varies.

## In the shader (`voxel.frag.hlsl`)

- UVs come from the world position on the face's plane, so greedy-merged faces tile seamlessly
  (`frac` inside the tile, with `SampleGrad` gradients from the continuous UVs).
- The vertical coordinate on side faces counts down from the block's top, so partial blocks
  **crop** their side texture instead of squashing it (the vertex carries the cell's top height
  in quarters).
- Opaque blocks blend the texture over the debug colour by the texture's alpha; cross plants
  discard transparent texels.
- A face with variants picks one with a per-cell hash of its own (not the brightness one), so all
  faces of one block cell use the same variant number.

## Hot reload (Dev client)

The client watches `assets/textures/blocks/` (`.png`) and `assets/data/blocks/` (`.json`) and
checks twice a second. Adding, changing or deleting a PNG, or changing a block's `textures`,
re-packs the atlas and the lookup buffer in place: no restart, no remesh. The F3 Debug window shows
"Textures: N tiles in the atlas, M hot reloads".

Try it: with the client running, copy a 64×64 PNG to `textures/blocks/test.png` and set
`"textures": { "top": "test" }` on a block. It appears within about a second.

Changing which *blocks* exist, or their shapes, still needs a restart (that's world data, part
of the content hash).

