// Colour grade (docs/RENDERING_GRADE.md): reads the linear HDR scene and writes the window.
//   1. exposure and white balance       (linear light)
//   2. contrast around mid grey, saturation
//   3. tone curve: ACES fitted or Khronos PBR Neutral -> display range 0..1
//   4. lift / gamma / gain               (display range)
//   5. vignette, then 2.2 gamma for the UNORM swapchain
// SDL_GPU conventions: fragment samplers t#/s#/space2, uniforms b#/space3 (docs/SHADERS.md).
Texture2D<float4> u_scene : register(t0, space2);
SamplerState u_sampler : register(s0, space2);

cbuffer GradeUniforms : register(b0, space3)
{
    float4 u_tone;    // x exposure multiplier, y contrast, z saturation, w 1 / gamma
    float4 u_balance; // rgb white balance, w curve (0 = ACES, 1 = Neutral)
    float4 u_lift;    // rgb lift, w vignette
    float4 u_gain;    // rgb gain, w aspect (width / height)
};

struct PSIn
{
    float4 position : SV_Position;
    float2 uv       : TEXCOORD0;
};

float3 acesFitted(float3 c)
{
    // Narkowicz's fit.
    return saturate((c * (2.51 * c + 0.03)) / (c * (2.43 * c + 0.59) + 0.14));
}

float3 pbrNeutral(float3 c)
{
    // Khronos PBR Neutral: near-linear up to 0.76, then a soft shoulder that keeps hue.
    const float startCompression = 0.8 - 0.04;
    const float desaturation = 0.15;
    const float x = min(c.r, min(c.g, c.b));
    const float offset = x < 0.08 ? x - 6.25 * x * x : 0.04;
    c -= offset;
    const float peak = max(c.r, max(c.g, c.b));
    if (peak < startCompression) return c;
    const float d = 1.0 - startCompression;
    const float newPeak = 1.0 - d * d / (peak + d - startCompression);
    c *= newPeak / peak;
    const float g = 1.0 - 1.0 / (desaturation * (peak - newPeak) + 1.0);
    return lerp(c, newPeak.xxx, g);
}

float4 main(PSIn i) : SV_Target0
{
    float3 c = max(u_scene.Sample(u_sampler, i.uv).rgb, 0.0);

    // 1-2: linear light.
    c *= u_tone.x * u_balance.rgb;
    const float kMidGrey = 0.18;
    c = kMidGrey * pow(c / kMidGrey + 1e-6, u_tone.y);
    const float luma = dot(c, float3(0.2126, 0.7152, 0.0722));
    c = max(lerp(luma.xxx, c, u_tone.z), 0.0);

    // 3: tone curve.
    c = saturate(u_balance.w > 0.5 ? pbrNeutral(c) : acesFitted(c));

    // 4: lift / gamma / gain.
    c = saturate(u_gain.rgb * (c + u_lift.rgb * (1.0 - c)));
    c = pow(c, u_tone.w);

    // 5: vignette (round, whatever the aspect), then display gamma.
    const float2 v = (i.uv - 0.5) * float2(u_gain.w, 1.0);
    c *= 1.0 - u_lift.w * smoothstep(0.35, 1.0, length(v) * 1.25);
    return float4(pow(c, 1.0 / 2.2), 1.0);
}
