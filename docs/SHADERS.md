# Shaders

## Pipeline

```
code/shaders/<name>.<vert|frag>.hlsl
    └─ scripts/compile_shaders.ps1 ──► cache/shaders/dxil/<name>.<stage>.dxil    (D3D12)
                                       cache/shaders/spirv/<name>.<stage>.spv    (Vulkan)
    └─ ... -Embed ───────────────────► code/embedded/EmbeddedShaders.inc         (fallback, committed)
```

At runtime the client picks the format its SDL_GPU device supports (DXIL first, then SPIR-V), then
loads `cache:/shaders/...` and falls back to `embedded:/shaders/...`. The F3 Debug window shows which source
it used. Entry point is always `main`.

## Compiler

The spec calls for **SDL_shadercross**. It has no official release yet (only CI artifacts that
need a GitHub sign-in), so Stage 0 compiles with Microsoft **DXC** (`cache/tools/dxc`, fetched by
`setup.ps1`) using profiles `vs_6_0`/`ps_6_0`, plus `-spirv -fspv-target-env=vulkan1.0`. DXC is
the compiler shadercross itself wraps, and the resource layout below is identical. Once a
shadercross binary is in `cache/tools/shadercross/`, run `compile_shaders.ps1 -Compiler shadercross`,
which also adds a path to MSL for Metal.
See [ADR-0003](decisions/ADR-0003-dxc-until-shadercross.md).

## SDL_GPU resource binding rules (HLSL)

| Stage | Sampled textures / storage | Samplers | Uniform buffers |
|---|---|---|---|
| Vertex | `t#, space0` | `s#, space0` | `b#, space1` |
| Fragment | `t#, space2` | `s#, space2` | `b#, space3` |

Push uniforms with `SDL_PushGPUVertexUniformData` / `SDL_PushGPUFragmentUniformData` (slot = `b#`),
and set `num_uniform_buffers` etc. in `SDL_GPUShaderCreateInfo` to match. Within a stage's texture
space the order is sampled textures, then storage textures, then storage buffers.

**Storage buffers must be `ByteAddressBuffer`** (read with `Load4(byteOffset)` + `asfloat`), not
`StructuredBuffer<T>`. SDL_GPU's D3D12 backend binds storage buffers as *raw* views; indexing a
`StructuredBuffer` through a raw view reads element 0 for every index. It works on Vulkan and is
silently wrong on D3D12, which is how Stage 1 first rendered every block magenta.

## Shaders (Stage 1)

| Shader | Resources | Purpose |
|---|---|---|
| `sky.vert` / `sky.frag` | frag `b0`: inverse rotation-only view-proj, sun dir, zenith/horizon/ground colours | full-screen gradient sky + sun disc |
| `grade.vert` / `grade.frag` | frag `t0` / `s0`: the HDR scene (nearest); `b0`: grade uniforms | the colour grade (RENDERING_GRADE.md): exposure, white balance, contrast, saturation, ACES or Neutral tone curve, lift / gamma / gain, vignette, 2.2 gamma into the window |
| `voxel.vert` | vertex input `uint2` (`TEXCOORD0`); `b0`: view-proj; `b1`: chunk origin | decodes the 8-byte packed vertex (see WORLD_ENGINE.md) |
| `voxel.frag` | `t0`: materials (32 B each), `t1`: point lights (32 B each); `b0`: shading uniforms | sun + ambient + AO + sky visibility + point lights + fog (linear light; the grade pass tonemaps); the hover glow on one block cell (GAME_UI.md, Hover highlight) |
| `model.vert` | vertex inputs: position, normal, UV, face (slot 0, per vertex); world rows (three `float4`), then six packed RGBA face colours, the texture base and flags (two `uint4`) (slot 1, per instance); `b0`: view-proj; `t0`: face texture rectangles (`float4` each) | Stage 7 primitive models (MODELS_AND_ANIMATION.md): normals from the matrix's cofactors, so scaled nodes light correctly; picks the face's colour and texture rectangle; texture flag bit 24 (`model::kTexFlagHighlight`) passes the hover glow on |
| `model.frag` | `t0` / `s0`: the model texture atlas (nearest); `b0`: entity shading uniforms | face colour × texture, alpha cut-out below 0.5, the entity lighting and fog; the hover glow (colour in the entity shading uniforms) on flagged parts |
| `particle.vert` | per-instance vertex input, four `float4` (`TEXCOORD0..3`: position and size, colour and alpha, sprite rectangle, stretch axis and rotation), the quad's corners from `SV_VertexID` (6 vertices, no quad buffer); `b0`: view-proj, camera position | camera-facing or velocity-stretched particles ([VFX.md](VFX.md)); fades quads within a metre of the eye |
| `particle.frag` | `t0` / `s0`: the particle atlas (linear), `t1`: point lights (32 B each); `b0`: shading uniforms (sun, sky and ground ambient, fog, camera, lit flag and light count) | sprite or procedural soft dot × colour; the alpha pipeline lights `alpha` particles (sun, ambient, point lights) and fogs them, `emit` particles (negative alpha) are unlit but fogged; the additive pipeline fades with fog |
| `sign.vert` | no vertex input: the quad from `SV_VertexID` (6 vertices); `b0`: view-proj; `b1`: centre, right and up half extents (`float4` each) | one face of a town signpost ([TOWNS.md](TOWNS.md#signposts)), a Bazaar stall's sign or a goods card ([TOWNS.md](TOWNS.md#bazaar-stalls-in-the-world)): a quad facing `cross(right, up)`, back-face culled |
| `sign.frag` | `t0` / `s0`: the sign's baked texture (trilinear, anisotropic), `t1`: point lights (32 B each); `b0`: shading uniforms (sun, sky and ground ambient, fog, camera, light count) | the texture, cut out below half alpha (signs are opaque; goods cards show their icon's shape), lit like the models (sun, hemisphere ambient) plus the point lights, then fog. Drawn after the models with depth test and write, so closer blocks hide it |
| `ui.vert` / `ui.frag` | vertex input `float2` pixel position, `float2` UV, `ubyte4` colour; vert `b0`: 2 / framebuffer size; frag `t0` / `s0`: the UI atlas | the game UI (Stage 6B, GAME_UI.md): textured quads, straight alpha, scissored |
| `mark.vert` (+ `ui.frag`) | vertex input `float3` pixel position and reversed-Z depth, `float2` UV, `ubyte4` colour (ImGui's `IM_COL32` byte order); `b0`: 2 / framebuffer size; frag `t0` / `s0`: ImGui's font texture | world marks (GAME_UI.md, "World marks"): quest marks and target rings, drawn after the grade, depth-tested against the world's depth buffer (`GREATER_OR_EQUAL`, no write), straight alpha |

The world shaders (sky, voxel, water, model, entity, sign, particle) write **linear light** into the HDR scene
target; only `grade.frag` applies a tone curve and gamma. The UI shaders draw into the window after
the grade.

All of these are engine shaders. They live in `code/shaders` and are embedded as fallbacks (`-Embed`),
so the client renders with an empty cache. The Stage 0 `debug_triangle` was retired.

## Adding a shader

1. Add `code/shaders/foo.vert.hlsl` and `foo.frag.hlsl`. Content-specific shaders can go in
   `assets/shaders` once a material system needs them.
2. Run `scripts/compile_shaders.ps1`. Add `-Embed` only for engine shaders that must work with an
   empty cache.
3. Load them through the VFS as `Renderer::loadShader` does, declaring the uniform/storage counts.
