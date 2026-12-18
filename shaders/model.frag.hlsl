// Primitive models: face colour times the face texture (alpha-tested), lit like the avatars:
// sun + hemisphere ambient + fog. SDL_GPU conventions: fragment samplers t#/s#/space2, uniforms
// b#/space3 (docs/SHADERS.md).
Texture2D<float4> g_tex         : register(t0, space2);
SamplerState      g_sampler     : register(s0, space2);
Texture2D<float4> g_compTex     : register(t1, space2);
SamplerState      g_compSampler : register(s1, space2);

cbuffer EntityShading : register(b0, space3)
{
    float4 u_sunDir;     // xyz towards the sun, w intensity
    float4 u_sunColor;   // rgb
    float4 u_skyAmbient; // rgb
    float4 u_groundAmbient;
    float4 u_fogColor;   // rgb, w = fog start
    float4 u_camPos;     // xyz, w = fog end
    float4 u_highlight;  // rgb hover glow for parts flagged with it
};

struct PSIn
{
    float4 position : SV_Position;
    float3 world    : TEXCOORD0;
    float3 normal   : TEXCOORD1;
    float4 color    : TEXCOORD2;
    float2 uv       : TEXCOORD3;
    nointerpolation uint textured : TEXCOORD4; // bit 0 textured, bit 1 hover highlight, bit 2 composite atlas
};

// Hover highlight (docs/GAME_UI.md): an even glow plus a brighter rim, so the outline reads.
float3 hoverGlow(float3 n, float3 world, float3 glowColor)
{
    const float facing = saturate(dot(n, normalize(u_camPos.xyz - world)));
    const float rim = 1.0 - facing;
    return glowColor * (0.35 + 1.4 * rim * rim);
}

float4 main(PSIn i) : SV_Target0
{
    float3 albedo = pow(i.color.rgb, 2.2);
    float alpha = i.color.a;
    if ((i.textured & 1u) != 0u)
    {
        const float4 t = ((i.textured & 4u) != 0u) ? g_compTex.Sample(g_compSampler, i.uv) : g_tex.Sample(g_sampler, i.uv);
        if (i.color.a >= 0.999)
        {
            if (t.a < 0.5) discard;
        }
        else
        {
            alpha *= t.a;
            if (alpha < 0.004) discard;
        }
        albedo *= t.rgb;
    }
    const float3 n = normalize(i.normal);
    float3 light = u_sunColor.rgb * (u_sunDir.w * saturate(dot(n, u_sunDir.xyz)));
    light += lerp(u_groundAmbient.rgb, u_skyAmbient.rgb, n.y * 0.5 + 0.5);
    float3 color = albedo * light;
    if ((i.textured & 2u) != 0u) color += hoverGlow(n, i.world, u_highlight.rgb);
    const float d = length(i.world - u_camPos.xyz);
    const float fog = saturate((d - u_fogColor.w) / max(u_camPos.w - u_fogColor.w, 1.0));
    color = lerp(color, u_fogColor.rgb, fog * fog);
    return float4(color, alpha);
}
