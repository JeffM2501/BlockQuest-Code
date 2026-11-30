// Voxel chunk fragment shader: directional sun + hemisphere ambient, baked per-vertex AO and sky
// visibility, up to 64 point lights, per-voxel colour variation and distance fog.
// SDL_GPU conventions: fragment storage buffers t#/space2, uniforms b#/space3 (docs/SHADERS.md).

// Storage buffers are ByteAddressBuffers: SDL_GPU's D3D12 backend binds storage buffers as raw
// views, where StructuredBuffer indexing would read element 0 for every index (works on Vulkan,
// silently wrong on D3D12). See docs/SHADERS.md.
//   g_materials: per material 32 bytes = float4 color (linear RGB), float4 params (x tint, y emissive)
//   g_lights:    per light    32 bytes = float4 posRadius, float4 colorIntensity (flicker applied)
ByteAddressBuffer g_materials : register(t0, space2);
ByteAddressBuffer g_lights    : register(t1, space2);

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
    float4 u_misc;        // x = light count, y = time, z = ambient floor in caves
};

struct PSIn
{
    float4 position : SV_Position;
    float3 world    : TEXCOORD0;
    float3 normal   : TEXCOORD1;
    float  ao       : TEXCOORD2;
    float  sky      : TEXCOORD3;
    nointerpolation uint material : TEXCOORD4;
};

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
