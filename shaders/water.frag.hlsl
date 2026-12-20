// Water surfaces (docs/WATER.md). Drawn after the opaque world with alpha blending and no depth
// writes, with the voxel vertex shader (same packed vertices, from ChunkMesh::waterIndices).
// Same bindings as voxel.frag.hlsl: atlas + sampler, then materials, lights, lookup; one uniform
// block (u_misc.w = 1 while the camera is under water).
Texture2D<float4> g_atlas   : register(t0, space2);
SamplerState      g_sampler : register(s0, space2);
ByteAddressBuffer g_materials : register(t1, space2);
ByteAddressBuffer g_lights    : register(t2, space2);
ByteAddressBuffer g_lookup    : register(t3, space2);

cbuffer ShadingUniforms : register(b0, space3)
{
    float4 u_sunDir;        // xyz towards the sun, w intensity
    float4 u_sunColor;      // rgb
    float4 u_skyAmbient;    // rgb from above
    float4 u_groundAmbient; // rgb from below
    float4 u_fogColor;      // rgb, w = fog start distance
    float4 u_camPos;        // xyz, w = fog end distance
    float4 u_misc;          // x = light count, y = time, z = cave ambient floor, w = 1 under water
};

struct PSIn
{
    float4 position : SV_Position;
    float3 world    : TEXCOORD0;
    float3 normal   : TEXCOORD1;
    float  ao       : TEXCOORD2;
    float  sky      : TEXCOORD3;
    nointerpolation uint material : TEXCOORD4;
    nointerpolation uint normalIdx : TEXCOORD5;
    nointerpolation uint topCross  : TEXCOORD6;
    float2 spriteUV : TEXCOORD7;
};

float4 main(PSIn i) : SV_Target0
{
    const float4 matColor = asfloat(g_materials.Load4(i.material * 32u));
    const float4 matParams = asfloat(g_materials.Load4(i.material * 32u + 16u));
    const bool emissive = matParams.y > 0.0;
    const float t = u_misc.y;
    const float3 w = i.world;
    // Sloped surfaces (ramps down a one-block step) have the diagonal normals 6..9.
    const bool slope = i.normalIdx >= 6u;
    const bool top = i.normalIdx == 2u || i.normalIdx == 3u || slope;

    // Ripples: two crossing sine fields bend the surface normal (tops), falls streak downwards (sides).
    float3 n = normalize(i.normal);
    if (top && !emissive)
    {
        const float a = sin(w.x * 1.7 + t * 1.3) + sin(w.z * 2.3 - t * 1.1);
        const float b = sin((w.x + w.z) * 1.1 - t * 0.9) + cos(w.z * 1.3 + t * 1.6);
        n = normalize(n + float3(a, 0.0, b) * 0.06);
    }

    // Texture: water scrolls smoothly; emissive liquid (lava) creeps more slowly with a molten swirl.
    float3 albedo = matColor.rgb;
    const uint face = slope ? 2u : i.normalIdx;
    const float4 tile = asfloat(g_lookup.Load4((i.material * 8u + face) * 16u));
    const float speed = emissive ? 0.3 : 1.0;
    float2 uv = top ? w.xz * 0.5 + float2(t * 0.03, t * 0.02) * speed : float2(w.x + w.z, -w.y + t * 0.8 * speed);
    if (slope) uv = w.xz * 0.5 - normalize(i.normal.xz) * (t * 0.6 * speed);
    if (emissive && top)
        uv += float2(sin(w.z * 2.1 + t * 0.7), cos(w.x * 1.9 - t * 0.6)) * 0.025;
    const float2 dx = ddx(uv) * tile.z, dy = ddy(uv) * tile.z;
    if (tile.w >= 1.0)
    {
        const float4 tex = g_atlas.SampleGrad(g_sampler, tile.xy + frac(uv) * tile.z, dx, dy);
        albedo = lerp(albedo, tex.rgb, tex.a);
    }

    const bool under = u_misc.w > 0.5;
    float3 color;
    float alpha;
    if (emissive)
    {
        // Molten glow: bright magma veins radiate day and night (and in pitch-dark caves), while
        // cooler crust plates keep rich contrast without mirroring the sky.
        const float pulse = 0.92 + 0.08 * sin(w.x * 1.3 + w.z * 1.7 + t * 1.8);
        const float lum = dot(albedo, float3(0.299, 0.587, 0.114));
        color = albedo * (0.35 + 0.65 * matParams.y * (0.35 + 0.95 * lum) * pulse);
        alpha = under ? 0.88 : 0.98;
    }
    else
    {
        albedo *= 0.45; // water absorbs: darker and richer than the texture alone

        // Light: sun and sky like the terrain, plus a sun glint.
        const float sky = i.sky * i.sky;
        const float3 toCam = normalize(u_camPos.xyz - w);
        float3 light = u_sunColor.rgb * (u_sunDir.w * saturate(dot(n, u_sunDir.xyz)) * sky);
        light += u_skyAmbient.rgb * (u_misc.z + (1.0 - u_misc.z) * sky);
        color = albedo * light;
        const float3 h = normalize(u_sunDir.xyz + toCam);
        // (A flat slope facing the sun would light up whole: tumbling water breaks the glint up.)
        color += u_sunColor.rgb * (pow(saturate(dot(n, h)), 120.0) * (slope ? 0.1 : 1.5) * u_sunDir.w * sky);

        // Fresnel: grazing angles reflect the sky and turn opaque; looking straight down sees through.
        const float facing = saturate(abs(dot(n, toCam)));
        float fresnel = 0.04 + 0.96 * pow(1.0 - facing, 5.0);
        if (slope) fresnel = min(fresnel, 0.25); // tumbling water down a step doesn't mirror the sky
        if (!under) color = lerp(color, u_fogColor.rgb * (0.4 + 0.6 * sky), fresnel * 0.35);
        alpha = lerp(0.72, 0.95, fresnel);
        if (!top || slope) alpha = max(alpha, 0.78); // falls, slopes and sides read as moving water
        if (under) alpha = 0.55;            // the surface from below
    }

    const float camDist = length(w - u_camPos.xyz);
    const float fog = saturate((camDist - u_fogColor.w) / max(u_camPos.w - u_fogColor.w, 1.0));
    color = lerp(color, u_fogColor.rgb, fog * fog);
    alpha = lerp(alpha, 1.0, fog * fog);
    return float4(color, alpha);
}
