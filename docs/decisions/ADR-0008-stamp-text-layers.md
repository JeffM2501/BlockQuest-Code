# ADR-0008: Author stamps as JSON text layers until the Stamp Builder exists

**Status:** accepted (Stage 1, 2026-11-30). Stage 7: the Stamp Builder writes this same format,
so text layers stay the saved form; stamps over 32,768 cells switch to `body_file` (ADR-0027).

**Context.** Stage 1 needs several hand-built POI stamps that use full, partial and ramp blocks.
The visual Stamp Builder is Stage 7. The binary `BQST` body defined in Stage 0 can't be edited by
hand, and it lives in Git LFS, where diffs are useless.

**Decision.** A stamp's JSON can carry its body as a **palette + ASCII layers**: one array of row
strings per Y layer, one character per voxel, where a space means "keep terrain". `StampCooker`
(`cookStampLayers`) validates it strictly (exact sizes, known blocks, shapes the block allows) and
produces a normal `StampBody`. If a JSON instead names `body_file`, the binary `.bqstamp` is used.
That is the path the Stage 7 builder takes.

**Consequences.**
- Stamps are reviewable in diffs and editable in any text editor. Shapes and orientations are
  explicit in the palette.
- Large stamps such as villages get unwieldy as text. Those wait for the builder.
- Dev builds cook on load, which takes about 1 ms per stamp. The Stage 6 cooker can write `.bqstamp`
  into Release packs, so shipping never parses text layers.
- The "keep" cell needs a sentinel in binary bodies: `kStampKeepVoxel` (material 4095, shape
  Empty). Material id 4095 is therefore reserved.
