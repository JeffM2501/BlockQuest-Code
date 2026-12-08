# ADR-0012: Runtime texture atlas with a lookup buffer, no atlas UVs in meshes

**Status:** accepted (Stage 3, 2026-11-30)

**Context.** Blocks need textures from loose PNGs, modders must be able to add textures without
tools, and the Dev client must pick up a new PNG without a restart. Chunk meshes are expensive to
rebuild (hundreds of chunks), and the vertex format is a compact two-word layout.

**Decision.**
- **Pack at runtime.** The client packs every 16×16 PNG under `assets:/textures/blocks` into one
  power-of-two atlas: 32 px slots with an 8 px extruded gutter, sorted by id, 4 mips. Decoding
  uses vendored `stb_image` (PNG only, no stdio).
- **Meshes stay texture-free.** A vertex carries only the material (as before), a face id, the
  cell's top height and sprite corner bits. A GPU lookup buffer maps `material × 8 + face` to the
  tile origin and flags; the fragment shader derives UVs from the world position.
- **Hot reload = rebuild two GPU resources.** On a file change the client re-packs the atlas and
  rewrites the lookup buffer. Meshes are untouched.
- **Fallback.** Missing or wrong-sized textures map to a checker tile, with a warning.

**Consequences.**
- Adding or changing textures costs ~10 ms of packing and no remeshing.
- Greedy-merged faces tile correctly because UVs come from world position (needs `SampleGrad`
  with continuous gradients, and gutters for mips).
- Partial blocks can crop instead of squash, because the shader knows the top height.
- One atlas limits us to about (8192 / 32)² = 65k tiles; plenty for now. Larger tiles would need
  a texture array instead (a later change, contained in the packer and shader).
- Server and content hash are unaffected by textures: they're presentation only.

## Addendum: texture variants (2026-12)

Variants (`<id>~N.png`, [TEXTURES.md](../TEXTURES.md#variants)) keep the decision: meshes still
carry only the material, and the shader picks a variant per block cell. The lookup buffer grows
by one entry per extra variant per face, appended after the `material × 8` table, and the base
entry's `flags` gains the variant count and the index of those entries. No mesh or vertex format
change, and hot reload still only rewrites the buffer.
