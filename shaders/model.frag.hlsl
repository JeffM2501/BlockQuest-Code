// Primitive models: face colour times the face texture (alpha-tested), lit like the avatars:
// sun + hemisphere ambient + fog. SDL_GPU conventions: fragment samplers t#/s#/space2, uniforms
// b#/space3 (docs/SHADERS.md).
Texture2D<float4> g_tex     : register(t0, space2);
SamplerState      g_sampler : register(s0, space2);

cbuffer EntityShading : register(b0, space3)
{
    float4 u_sunDir;     // xyz towards the sun, w intensity
    float4 u_sunColor;   // rgb
    float4 u_skyAmbient; // rgb
    float4 u_groundAmbient;
    float4 u_fogColor;   // rgb, w = fog start
    float4 u_camPos;     // xyz, w = fog end
};

struct PSIn
{
    float4 position : SV_Position;
    float3 world    : TEXCOORD0;
    float3 normal   : TEXCOORD1;
    float4 color    : TEXCOORD2;
    float2 uv       : TEXCOORD3;
    nointerpolation uint textured : TEXCOORD4;
};

float3 tonemap(float3 c)
{
    c = saturate((c * (2.51 * c + 0.03)) / (c * (2.43 * c + 0.59) + 0.14));
    return pow(c, 1.0 / 2.2);
}

float4 main(PSIn i) : SV_Target0
{
    float3 albedo = pow(i.color.rgb, 2.2);
    if (i.textured != 0u)
    {
        const float4 t = g_tex.Sample(g_sampler, i.uv); // sRGB texture: already linear
        if (t.a < 0.5) discard;
        albedo *= t.rgb;
    }
    const float3 n = normalize(i.normal);
    float3 light = u_sunColor.rgb * (u_sunDir.w * saturate(dot(n, u_sunDir.xyz)));
    light += lerp(u_groundAmbient.rgb, u_skyAmbient.rgb, n.y * 0.5 + 0.5);
    float3 color = albedo * light;
    const float d = length(i.world - u_camPos.xyz);
    const float fog = saturate((d - u_fogColor.w) / max(u_camPos.w - u_fogColor.w, 1.0));
    color = lerp(color, u_fogColor.rgb, fog * fog);
    return float4(tonemap(color), 1.0);
}
