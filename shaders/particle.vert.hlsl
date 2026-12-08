// Particles (docs/VFX.md, docs/SHADERS.md): one quad per instance, built from SV_VertexID (6
// vertices, no vertex buffer for the quad). Instance buffer (bq/vfx/ParticleSystem.h
// ParticleInstance): centre + size, colour + alpha, atlas rect, velocity axis + rotation.
// Camera-facing quads turn towards the eye; velocity-aligned ones stretch along their axis.
// SDL_GPU conventions: vertex uniforms b#/space1.

cbuffer FrameUniforms : register(b0, space1)
{
    float4x4 u_viewProj;
    float4 u_camPos; // xyz
};

struct VSIn
{
    float4 posSize : TEXCOORD0;
    float4 color   : TEXCOORD1;
    float4 uv      : TEXCOORD2;
    float4 axisRot : TEXCOORD3;
    uint   vid     : SV_VertexID;
};

struct VSOut
{
    float4 position : SV_Position;
    float3 world    : TEXCOORD0;
    float4 color    : TEXCOORD1;
    float2 uv       : TEXCOORD2;
    float2 local    : TEXCOORD3; // -1..1 across the quad (the procedural soft dot)
    nointerpolation uint textured : TEXCOORD4;
};

static const float2 kCorners[6] = {
    float2(-1.0, -1.0), float2(1.0, -1.0), float2(1.0, 1.0),
    float2(-1.0, -1.0), float2(1.0, 1.0), float2(-1.0, 1.0)
};

VSOut main(VSIn i)
{
    const float2 c = kCorners[i.vid % 6u];
    const float3 p = i.posSize.xyz;
    const float half_ = i.posSize.w * 0.5;
    const float3 toCam = u_camPos.xyz - p;
    const float dist = max(length(toCam), 1e-3);
    const float3 f = toCam / dist;

    float3 world;
    const float3 axis = i.axisRot.xyz;
    if (dot(axis, axis) > 1e-8)
    {
        // Streak: the long side along the motion, the short side across it, facing the eye.
        float3 side = cross(axis, f);
        const float sl = length(side);
        side = sl > 1e-5 ? side / sl : float3(1.0, 0.0, 0.0);
        world = p + side * (half_ * c.x) + axis * (0.5 * c.y);
    }
    else
    {
        const float3 upRef = abs(f.y) > 0.99 ? float3(0.0, 0.0, 1.0) : float3(0.0, 1.0, 0.0);
        const float3 right = normalize(cross(upRef, f));
        const float3 up = cross(f, right);
        float sn, cs;
        sincos(i.axisRot.w, sn, cs);
        const float3 r = right * cs + up * sn;
        const float3 u = up * cs - right * sn;
        world = p + (r * c.x + u * c.y) * half_;
    }

    VSOut o;
    o.world = world;
    o.position = mul(u_viewProj, float4(world, 1.0));
    o.color = i.color; // a negative alpha marks an unlit ("emit") particle: the sign is kept
    // Fade quads right at the eye, so a burst in your face doesn't fill the screen.
    o.color.a *= saturate((dist - 0.35) / 1.2);
    o.uv = lerp(i.uv.xy, i.uv.zw, float2(c.x * 0.5 + 0.5, 0.5 - c.y * 0.5));
    o.local = c;
    o.textured = i.uv.z > 0.0 ? 1u : 0u;
    return o;
}
