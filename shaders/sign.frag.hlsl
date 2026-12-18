// Town signposts, and Bazaar stall signs and goods cards: the baked texture (opaque, or cut out
// below half alpha), lit like the models: sun + hemisphere ambient, plus the point lights, then fog. Drawn in the opaque pass,
// so it is depth-tested and hidden by anything closer. SDL_GPU conventions: fragment textures
// t#/s#/space2, storage buffers after them, uniforms b#/space3 (docs/SHADERS.md).
Texture2D<float4> g_tex     : register(t0, space2);
SamplerState      g_sampler : register(s0, space2);
ByteAddressBuffer g_lights  : register(t1, space2); // float4 posRadius, float4 colorIntensity

cbuffer SignShading : register(b0, space3)
{
    float4 u_sunDir;     // xyz towards the sun, w intensity
    float4 u_sunColor;   // rgb
    float4 u_skyAmbient; // rgb
    float4 u_groundAmbient;
    float4 u_fogColor;   // rgb, w = fog start
    float4 u_camPos;     // xyz, w = fog end
    float4 u_misc;       // y = light count
};

struct PSIn
{
    float4 position : SV_Position;
    float3 world    : TEXCOORD0;
    float3 normal   : TEXCOORD1;
    float2 uv       : TEXCOORD2;
};

float4 main(PSIn i) : SV_Target0
{
    const float4 texel = g_tex.Sample(g_sampler, i.uv); // sRGB texture: already linear
    if (texel.a < 0.5) discard; // cut out: the Bazaar's goods cards (stage 13); signs are opaque
    const float3 albedo = texel.rgb;
    const float3 n = normalize(i.normal);
    float3 light = u_sunColor.rgb * (u_sunDir.w * saturate(dot(n, u_sunDir.xyz)));
    light += lerp(u_groundAmbient.rgb, u_skyAmbient.rgb, n.y * 0.5 + 0.5);
    const uint count = (uint)u_misc.y;
    for (uint li = 0; li < count; ++li)
    {
        const float4 pr = asfloat(g_lights.Load4(li * 32u));
        const float4 ci = asfloat(g_lights.Load4(li * 32u + 16u));
        const float3 toLight = pr.xyz - i.world;
        const float dist = length(toLight);
        if (dist >= pr.w) continue;
        const float ratio = dist / pr.w;
        float window = saturate(1.0 - ratio * ratio * ratio * ratio);
        window *= window;
        const float facing = saturate(dot(n, toLight / max(dist, 0.001)));
        light += ci.rgb * (ci.w * window * facing / (dist * dist * 0.35 + 1.0));
    }
    float3 color = albedo * light;
    const float d = length(i.world - u_camPos.xyz);
    const float fog = saturate((d - u_fogColor.w) / max(u_camPos.w - u_fogColor.w, 1.0));
    color = lerp(color, u_fogColor.rgb, fog * fog);
    return float4(color, 1.0);
}
