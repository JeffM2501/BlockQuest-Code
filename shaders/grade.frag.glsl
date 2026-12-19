#version 430 core
// Colour grade: reads the linear HDR scene and writes the window.
uniform sampler2D u_scene;
uniform vec4 u_tone;    // x exposure, y contrast, z saturation, w 1 / gamma
uniform vec4 u_balance; // rgb white balance, w curve (0 = ACES, 1 = Neutral)
uniform vec4 u_lift;    // rgb lift, w vignette
uniform vec4 u_gain;    // rgb gain, w aspect (width / height)

in vec2 v_uv;
out vec4 fragColor;

vec3 acesFitted(vec3 c)
{
    return clamp((c * (2.51 * c + 0.03)) / (c * (2.43 * c + 0.59) + 0.14), 0.0, 1.0);
}

vec3 pbrNeutral(vec3 c)
{
    const float startCompression = 0.8 - 0.04;
    const float desaturation = 0.15;
    float x = min(c.r, min(c.g, c.b));
    float offset = x < 0.08 ? x - 6.25 * x * x : 0.04;
    c -= offset;
    float peak = max(c.r, max(c.g, c.b));
    if (peak < startCompression) return c;
    float d = 1.0 - startCompression;
    float newPeak = 1.0 - d * d / (peak + d - startCompression);
    c *= newPeak / peak;
    float g = 1.0 - 1.0 / (desaturation * (peak - newPeak) + 1.0);
    return mix(c, vec3(newPeak), g);
}

void main()
{
    vec3 c = max(texture(u_scene, v_uv).rgb, 0.0);

    c *= u_tone.x * u_balance.rgb;
    const float kMidGrey = 0.18;
    c = kMidGrey * pow(c / kMidGrey + 1e-6, vec3(u_tone.y));
    float luma = dot(c, vec3(0.2126, 0.7152, 0.0722));
    c = max(mix(vec3(luma), c, u_tone.z), 0.0);

    c = clamp(u_balance.w > 0.5 ? pbrNeutral(c) : acesFitted(c), 0.0, 1.0);

    c = clamp(u_gain.rgb * (c + u_lift.rgb * (1.0 - c)), 0.0, 1.0);
    c = pow(c, vec3(u_tone.w));

    vec2 v = (v_uv - 0.5) * vec2(u_gain.w, 1.0);
    c *= 1.0 - u_lift.w * smoothstep(0.35, 1.0, length(v) * 1.25);
    fragColor = vec4(pow(c, vec3(1.0 / 2.2)), 1.0);
}
