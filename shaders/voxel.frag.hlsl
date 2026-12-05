// Voxel chunk fragment shader: directional sun + hemisphere ambient, baked per-vertex AO and sky
// visibility, up to 64 point lights, per-voxel colour variation and distance fog.
// SDL_GPU conventions: fragment storage buffers t#/space2, uniforms b#/space3 (docs/SHADERS.md).

// Storage buffers are ByteAddressBuffers: SDL_GPU's D3D12 backend binds storage buffers as raw
// views, where StructuredBuffer indexing would read element 0 for every index (works on Vulkan,
// silently wrong on D3D12). See docs/SHADERS.md.
//   g_materials: per material 32 bytes = float4 color (linear RGB), float4 params (x tint, y emissive)
//   g_lights:    per light    32 bytes = float4 posRadius, float4 colorIntensity (flicker applied)
// Block texture atlas (ADR-0012): sampled texture first, then the storage buffers (SDL_GPU order).
Texture2D<float4> g_atlas   : register(t0, space2);
SamplerState      g_sampler : register(s0, space2);
ByteAddressBuffer g_materials : register(t1, space2);
ByteAddressBuffer g_lights    : register(t2, space2);
// Per (material, face): float4 {u0, v0, tile size in UV, flags (1 = textured, 2 = cutout)}.
ByteAddressBuffer g_lookup    : register(t3, space2);

struct Material
{
    float4 color;
    float4 params;
};

struct PointLight
{
    float4 posRadius;
    float4 colorIntensity;
};

Material loadMaterial(uint id)
{
    Material m;
    m.color = asfloat(g_materials.Load4(id * 32u));
    m.params = asfloat(g_materials.Load4(id * 32u + 16u));
    return m;
}

PointLight loadLight(uint i)
{
    PointLight l;
    l.posRadius = asfloat(g_lights.Load4(i * 32u));
    l.colorIntensity = asfloat(g_lights.Load4(i * 32u + 16u));
    return l;
}

cbuffer ShadingUniforms : register(b0, space3)
{
    float4 u_sunDir;      // xyz towards the sun, w intensity
    float4 u_sunColor;    // rgb
    float4 u_skyAmbient;  // rgb from above
    float4 u_groundAmbient; // rgb from below
    float4 u_fogColor;    // rgb, w = fog start distance
    float4 u_camPos;      // xyz, w = fog end distance
    float4 u_misc;        // x = light count, y = time, z = ambient floor in caves, w = plant fade distance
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

// Mesh normal index -> texture face: E W Top Bottom S N, then the 4 slope normals -> Slope.
uint textureFace(uint normalIdx, bool cross)
{
    if (cross) return 7u;
    return normalIdx >= 6u ? 6u : normalIdx;
}

float hash13(float3 p)
{
    p = frac(p * 0.1031);
    p += dot(p, p.zyx + 31.32);
    return frac((p.x + p.y) * p.z);
}

float3 tonemap(float3 c)
{
    // ACES fitted (Narkowicz), then gamma for the UNORM swapchain.
    c = saturate((c * (2.51 * c + 0.03)) / (c * (2.43 * c + 0.59) + 0.14));
    return pow(c, 1.0 / 2.2);
}

float4 main(PSIn i) : SV_Target0
{
    const Material mat = loadMaterial(i.material);
    const float3 n = normalize(i.normal);

    // Per-voxel brightness variation so flat colours read as blocks.
    const float3 voxel = floor(i.world - n * 0.01);
    const float h = hash13(voxel + float(i.material) * 0.173);
    float3 albedo = mat.color.rgb * (1.0 + (h - 0.5) * 2.0 * mat.params.x);

    // ---- block texture from the runtime atlas ------------------------------------------------
    const bool cross = (i.topCross >> 3) != 0u;
    // Plants (cross sprites) don't stop the third-person camera, so it can sit inside a tuft of
    // grass: fade them out close to the lens (a dither, as they are cutouts) instead of letting
    // giant blades fill the view.
    if (cross && u_misc.w > 0.0)
    {
        const float camDist = length(i.world - u_camPos.xyz);
        const uint2 px = uint2(i.position.xy) & 3u;
        const float bayer[16] = {0.0, 8.0, 2.0, 10.0, 12.0, 4.0, 14.0, 6.0, 3.0, 11.0, 1.0, 9.0, 15.0, 7.0, 13.0, 5.0};
        if (saturate((camDist - u_misc.w) / u_misc.w) <= (bayer[px.y * 4u + px.x] + 0.5) / 16.0) discard;
    }
    const uint face = textureFace(i.normalIdx, cross);
    const float4 tile = asfloat(g_lookup.Load4((i.material * 8u + face) * 16u));
    // Face-local UVs from world position. v counts down from the top of the block, so
    // partial-height blocks crop their side texture instead of squashing it.
    const uint hq = (i.topCross & 7u) == 0u ? 4u : (i.topCross & 7u);
    const float top = voxel.y + float(hq) * 0.25;
    const float3 w = i.world;
    float2 uv;
    float2 cont; // continuous version for gradients (no per-voxel jumps)
    if (cross)                      { uv = i.spriteUV; cont = uv; }
    else if (i.normalIdx == 0u)     { uv = float2(-w.z, top - w.y); cont = float2(-w.z, -w.y); }
    else if (i.normalIdx == 1u)     { uv = float2( w.z, top - w.y); cont = float2( w.z, -w.y); }
    else if (i.normalIdx == 4u)     { uv = float2( w.x, top - w.y); cont = float2( w.x, -w.y); }
    else if (i.normalIdx == 5u)     { uv = float2(-w.x, top - w.y); cont = float2(-w.x, -w.y); }
    else if (i.normalIdx <= 3u)     { uv = float2( w.x, w.z); cont = uv; }
    else if (i.normalIdx <= 7u)     { uv = float2( w.z, w.x); cont = uv; } // slope rising along x
    else                            { uv = float2( w.x, w.z); cont = uv; } // slope rising along z
    // Gradients are taken outside any branch (uniform control flow).
    const float2 dx = ddx(cont) * tile.z, dy = ddy(cont) * tile.z;
    if (tile.w >= 1.0)
    {
        const float2 local = cross ? saturate(uv) * 0.999 : frac(uv);
        const float4 tex = g_atlas.SampleGrad(g_sampler, tile.xy + local * tile.z, dx, dy);
        const bool cutout = cross || fmod(tile.w, 4.0) >= 2.0;
        if (cutout && tex.a < 0.5) discard;
        // Opaque blocks fill transparent texels (e.g. leaves) with the block colour.
        albedo = (cutout ? tex.rgb : lerp(mat.color.rgb, tex.rgb, tex.a)) * (1.0 + (h - 0.5) * 0.6 * mat.params.x);
    }

    // Smooth AO curve; sky visibility gates sun and sky light (caves go dark).
    const float ao = lerp(0.28, 1.0, i.ao * i.ao * (3.0 - 2.0 * i.ao));
    const float sky = i.sky * i.sky;

    const float ndl = saturate(dot(n, u_sunDir.xyz));
    float3 light = u_sunColor.rgb * (u_sunDir.w * ndl * sky);
    const float up = n.y * 0.5 + 0.5;
    light += lerp(u_groundAmbient.rgb, u_skyAmbient.rgb, up) * (u_misc.z + (1.0 - u_misc.z) * sky);
    light *= ao;

    // Point lights (torches, campfires): windowed inverse-square falloff, lit through AO only.
    const uint count = (uint)u_misc.x;
    for (uint li = 0; li < count; ++li)
    {
        const PointLight pl = loadLight(li);
        const float3 d = pl.posRadius.xyz - i.world;
        const float dist = length(d);
        const float r = pl.posRadius.w;
        if (dist >= r) continue;
        const float ratio = dist / r;
        float window = saturate(1.0 - ratio * ratio * ratio * ratio);
        window *= window;
        const float att = window / (dist * dist * 0.35 + 1.0);
        const float lambert = saturate(dot(n, d / max(dist, 1e-3))) * 0.75 + 0.25;
        light += pl.colorIntensity.rgb * (pl.colorIntensity.w * att * lambert) * lerp(0.55, 1.0, ao);
    }

    float3 color = albedo * light + mat.color.rgb * mat.params.y;

    // Distance fog into the sky colour.
    const float camDist = length(i.world - u_camPos.xyz);
    const float fog = saturate((camDist - u_fogColor.w) / max(u_camPos.w - u_fogColor.w, 1.0));
    color = lerp(color, u_fogColor.rgb, fog * fog);

    return float4(tonemap(color), 1.0);
}
