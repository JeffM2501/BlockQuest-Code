# Colour grade

The world is drawn in **linear light** into an HDR target (`R16G16B16A16_FLOAT`, the size of the
window). One full-screen pass then **grades** it and writes the window; the game UI and ImGui are
drawn after that, so they are never graded. Why: [ADR-0029](decisions/ADR-0029-hdr-scene-and-colour-grade.md).

```
world shaders (sky, voxel, models, avatars, water)  ->  HDR scene, linear light
grade.frag:  exposure, white balance -> contrast, saturation -> tone curve
             -> lift / gamma / gain -> vignette -> 2.2 gamma        ->  window
UI, ImGui                                                           ->  window
```

## Settings: `assets/render/grading.json`

Every key is optional; a missing key uses the neutral value. Unknown keys and values out of range
are errors: the client logs them and keeps the grade it had. The file is outside `data/`, so it is
**not part of the content hash**: changing it never stops a client from joining a server.

| Key | Neutral | Range | What it does |
|---|---|---|---|
| `exposure` | 0 | −4..4 | stops, in linear light: +1 is twice as bright, −1 half |
| `white_balance` | [1, 1, 1] | 0..4 each | multiplies red, green and blue before the curve; [0.97, 1, 1.03] is a little cooler |
| `contrast` | 1 | 0.25..4 | around mid grey (0.18): above 1 deepens shadows and lifts highlights |
| `saturation` | 1 | 0..3 | 0 is grey, 1 unchanged, above 1 more colourful |
| `curve` | `"aces"` | `"aces"`, `"neutral"` | the tone curve: ACES fitted is punchy and rolls bright colours off towards white; Khronos PBR Neutral keeps hue and saturation in the highlights |
| `lift` | [0, 0, 0] | −0.5..0.5 each | on the display range: raises (or, below 0, crushes) the shadows |
| `gamma` | 1 | 0.2..5 | the midtones: above 1 brightens them, below 1 darkens them |
| `gain` | [1, 1, 1] | 0..4 each | scales the highlights |
| `vignette` | 0 | 0..1 | how much the corners darken |

A colour can also be one number for all three channels (`"lift": 0.02`). Keys starting with `_`
are comments.

**The shipped grade** uses the Neutral curve, exposure −0.15, contrast 1.15, saturation 0.95,
gamma 0.95, a slightly cool white balance and a light vignette: grass in full sun keeps its
texture instead of going pale yellow.

**Tuning it:** run a Dev client and edit the file; every save re-grades the running game (the
client watches `assets:/render`, like block textures). `--screenshot` captures include the grade.

## Where it lives

| Piece | Where |
|---|---|
| Settings and parsing | `bq/render/ColorGrade.{h,cpp}` (Shared, so `test_color_grade` checks it) |
| Loading | `Renderer::loadColorGrade` (the client at start and on every save, the Editor at start) |
| The pass | `Renderer::renderFrame`, after the world pass; `grade.vert.hlsl`, `grade.frag.hlsl` |
| Uniforms | `GradeUniforms` in `RendererInternal.h` |

With every setting neutral and `"curve": "aces"`, the output is exactly what the scene shaders
drew before the grade pass existed.
