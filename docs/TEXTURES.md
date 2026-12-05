# Block Textures (Stage 3)

Block textures are PNG files packed into one atlas at runtime. Meshes never store atlas
coordinates (ADR-0012), so textures can change while the game runs without remeshing.

## Files and ids

- Put **16×16 RGBA PNGs** under `assets/textures/blocks/`. Subfolders are fine.
- A texture's **id** is its path under that folder without `.png`: `grass_top`,
  `plants/dandelion`.
- Other sizes are skipped with a warning (the 16×32 tall plants are skipped today). Faces that
  use a missing or skipped texture show the **magenta/black checker** (tile 0).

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

- Each tile gets a 32 px slot: the 16 px tile plus an 8 px gutter on every side, filled by
  extruding the tile's edges, so mip levels don't bleed between neighbours.
- Tiles are sorted by id, so the layout is reproducible.
- The atlas is the smallest power-of-two square that fits, up to the device limit (8192). Too many
  tiles is an error, not a silent drop.
- 4 mip levels (16 → 2 px per tile), box-filtered.
- Sampling: nearest for magnification (crisp pixels), linear between mips.
- A lookup buffer maps `material × 8 + face` to `{u0, v0, scale, flags}` (textured, cutout).
  Faces: east 0, west 1, top 2, bottom 3, south 4, north 5, slope 6, cross 7.

## In the shader (`voxel.frag.hlsl`)

- UVs come from the world position on the face's plane, so greedy-merged faces tile seamlessly
  (`frac` inside the tile, with `SampleGrad` gradients from the continuous UVs).
- The vertical coordinate on side faces counts down from the block's top, so partial blocks
  **crop** their side texture instead of squashing it (the vertex carries the cell's top height
  in quarters).
- Opaque blocks blend the texture over the debug colour by the texture's alpha; cross plants
  discard transparent texels.

## Hot reload (Dev client)

The client watches `assets/textures/blocks/` (`.png`) and `assets/data/blocks/` (`.json`) and
checks twice a second. Adding, changing or deleting a PNG, or changing a block's `textures`,
re-packs the atlas and the lookup buffer in place: no restart, no remesh. The F3 Debug window shows
"Textures: N tiles in the atlas, M hot reloads".

Try it: with the client running, copy a 16×16 PNG to `textures/blocks/test.png` and set
`"textures": { "top": "test" }` on a block. It appears within about a second.

Changing which *blocks* exist, or their shapes, still needs a restart (that's world data, part
of the content hash).

## Art guide (draft)

- 16×16, sRGB, straight alpha. Keep important detail away from the outer pixel row: edges are
  extruded into the gutter.
- Tile seamlessly in both directions: greedy meshing repeats one tile across large faces.
- Side textures are read top-down: put the "top edge" (grass overhang, snow cap) in the top
  rows; partial blocks show only the top part.
- Plants: transparent background, alpha either 0 or 255 (cutout, no blending).
