// Stage 0 debug shader: a vertex-coloured triangle generated from SV_VertexID (no vertex buffer).
// Proves the HLSL -> cache/shaders -> VFS -> SDL_GPU pipeline end to end.
//
// SDL_GPU resource conventions (same as SDL_shadercross):
//   vertex   uniforms: register(b#, space1)   textures/samplers: space0
//   fragment uniforms: register(b#, space3)   textures/samplers: space2

cbuffer FrameUniforms : register(b0, space1)
{
    float4 u_timeAspect; // x = seconds, y = width / height
};

struct VSOut
{
    float4 position : SV_Position;
    float4 color    : TEXCOORD0;
};

VSOut main(uint id : SV_VertexID)
{
    const float2 corners[3] = { float2(0.0, 0.55), float2(0.5, -0.4), float2(-0.5, -0.4) };
    const float3 colors[3]  = { float3(1.0, 0.35, 0.2), float3(0.2, 1.0, 0.45), float3(0.25, 0.45, 1.0) };

    float a = u_timeAspect.x * 0.6;
    float2 p = corners[id];
    float2 r = float2(p.x * cos(a) - p.y * sin(a), p.x * sin(a) + p.y * cos(a));
    r.x /= max(u_timeAspect.y, 0.01);

    VSOut o;
    o.position = float4(r, 0.0, 1.0);
    o.color = float4(colors[id], 1.0);
    return o;
}
