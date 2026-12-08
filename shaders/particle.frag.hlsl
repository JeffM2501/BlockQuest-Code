// Particles (docs/VFX.md): the sprite (or a procedural soft dot) times the particle colour, output
// premultiplied. The additive pipeline (magic, sparks) blends ONE + ONE and is unlit: its colour is
// HDR light. The alpha pipeline blends ONE + (1 - alpha): "alpha" particles (smoke, dust) are lit
// by the sun, the ambient light and the point lights; "emit" particles (flames: solid even in
// daylight) arrive with a negative alpha and are unlit. Both fog.
// SDL_GPU conventions: fragment textures t#/s#/space2, storage buffers after them, uniforms
// b#/space3 (docs/SHADERS.md).
Texture2D<float4> g_tex     : register(t0, space2);
SamplerState      g_sampler : register(s0, space2);
ByteAddressBuffer g_lights  : register(t1, space2); // float4 posRadius, float4 colorIntensity

cbuffer ParticleShading : register(b0, space3)
{
    float4 u_sunDir;     // xyz towards the sun, w intensity
    float4 u_sunColor;   // rgb
    float4 u_skyAmbient; // rgb
    float4 u_groundAmbient;
    float4 u_fogColor;   // rgb, w = fog start
    float4 u_camPos;     // xyz, w = fog end
    float4 u_misc;       // x = 1 lit (alpha pipeline), y = light count
};

struct PSIn
{
    float4 position : SV_Position;
    float3 world    : TEXCOORD0;
    float4 color    : TEXCOORD1;
    float2 uv       : TEXCOORD2;
    float2 local    : TEXCOORD3;
    nointerpolation uint textured : TEXCOORD4;
};

float4 main(PSIn i) : SV_Target0
{
    float4 tex;
    if (i.textured != 0u) tex = g_tex.Sample(g_sampler, i.uv);
    else
    {
        const float r2 = dot(i.local, i.local);
        const float a = saturate(1.0 - r2);
        tex = float4(1.0, 1.0, 1.0, a * a);
    }
    const bool emit = i.color.a < 0.0;
    float alpha = tex.a * abs(i.color.a);
    if (alpha <= 0.002) discard;
    float3 color = i.color.rgb * tex.rgb;

    const float d = length(i.world - u_camPos.xyz);
    const float fog = saturate((d - u_fogColor.w) / max(u_camPos.w - u_fogColor.w, 1.0));
    if (u_misc.x > 0.5 && !emit)
    {
        // No normal: half the sun, the average of sky and ground ambient, and the point lights.
        float3 light = u_sunColor.rgb * (u_sunDir.w * 0.45) + (u_skyAmbient.rgb + u_groundAmbient.rgb) * 0.5;
        const uint count = (uint)u_misc.y;
        for (uint li = 0; li < count; ++li)
        {
            const float4 pr = asfloat(g_lights.Load4(li * 32u));
            const float4 ci = asfloat(g_lights.Load4(li * 32u + 16u));
            const float dist = length(pr.xyz - i.world);
            if (dist >= pr.w) continue;
            const float ratio = dist / pr.w;
            float window = saturate(1.0 - ratio * ratio * ratio * ratio);
            window *= window;
            light += ci.rgb * (ci.w * window / (dist * dist * 0.35 + 1.0));
        }
        color *= light;
        color = lerp(color, u_fogColor.rgb, fog * fog);
    }
    else if (emit)
    {
        color = lerp(color, u_fogColor.rgb, fog * fog);
    }
    else
    {
        alpha *= 1.0 - fog * fog; // additive light fades into the fog
    }
    return float4(color * alpha, alpha);
}
