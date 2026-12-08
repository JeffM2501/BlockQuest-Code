# ADR-0029: An HDR scene target and one colour grade pass

**Status:** accepted (colour grade, 2026-12-07)

**Context.**
- The project owner found that bright sunlight washed out textures, and asked for a colour grading
  pass with gamma control.
- Five fragment shaders (voxel, water, model, avatar, sky) each ended with the same ACES curve and
  2.2 gamma. Water was alpha-blended after that curve, so its blending was done on display values.
- The fitted ACES curve pushes bright, saturated colours (grass in full sun) towards pale yellow.

**Decision.**
- **The world draws in linear light** into an `R16G16B16A16_FLOAT` target the size of the window.
  The scene shaders no longer tonemap.
- **One full-screen pass grades it** into the window: exposure, white balance, contrast, saturation,
  a choice of tone curve (ACES fitted or Khronos PBR Neutral), lift / gamma / gain, a vignette, then
  2.2 gamma (`grade.frag.hlsl`).
- **The settings live in `assets/render/grading.json`,** outside `data/`, so they are not part of the
  content hash: a client can be re-graded without matching the server. A Dev client re-grades live
  when the file is saved. The Editor uses the same grade.
- **The UI and ImGui draw after the grade,** straight into the window, so they are never graded.

**Consequences.**
- One more full-screen pass and an 8-byte-per-pixel target (about 16 MB at 1080p); negligible at
  our frame budget.
- Water now blends in linear light, which is correct; it is very slightly different from before.
- With every setting neutral and the ACES curve, the output matches the old per-shader curve
  exactly, so the grade can be changed without touching any scene shader.
- A future look-up table, bloom or per-area grades (night, caves, underwater) slot into the same
  pass.
