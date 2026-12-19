#version 430 core
// Water surfaces. Drawn after the opaque world with alpha blending and no depth writes.
uniform sampler2D u_atlas;

struct Material
{
    vec4 color;
    vec4 params;
};

layout(std430, binding = 1) readonly buffer MaterialsBuf { Material g_materials[]; };
layout(std430, binding = 3) readonly buffer LookupBuf    { vec4 g_lookup[]; };

uniform vec4 u_sunDir;
uniform vec4 u_sunColor;
uniform vec4 u_skyAmbient;
uniform vec4 u_groundAmbient;
uniform vec4 u_fogColor;
uniform vec4 u_camPos;
uniform vec4 u_misc;

in vec3 v_world;
in vec3 v_normal;
in float v_ao;
in float v_sky;
flat in uint v_material;
flat in uint v_normalIdx;
flat in uint v_topCross;
in vec2 v_spriteUV;
flat in float v_waterTop;

out vec4 fragColor;

void main()
{
    vec4 matColor = g_materials[v_material].color;
    float t = u_misc.y;
    vec3 w = v_world;
    bool slope = v_normalIdx >= 6u;
    bool top = v_normalIdx == 2u || v_normalIdx == 3u || slope;

    vec3 n = normalize(v_normal);
    if (top)
    {
        float a = sin(w.x * 1.7 + t * 1.3) + sin(w.z * 2.3 - t * 1.1);
        float b = sin((w.x + w.z) * 1.1 - t * 0.9) + cos(w.z * 1.3 + t * 1.6);
        n = normalize(n + vec3(a, 0.0, b) * 0.06);
    }

    vec3 albedo = matColor.rgb;
    uint face = slope ? 2u : v_normalIdx;
    vec4 tile = g_lookup[v_material * 8u + face];
    vec2 uv = top ? w.xz * 0.5 + vec2(t * 0.03, t * 0.02) : vec2(w.x + w.z, -w.y + t * 0.8);
    if (slope) uv = w.xz * 0.5 - normalize(v_normal.xz) * (t * 0.6);
    vec2 dx = dFdx(uv) * tile.z;
    vec2 dy = dFdy(uv) * tile.z;
    if (tile.w >= 1.0)
    {
        vec4 tex = textureGrad(u_atlas, tile.xy + fract(uv) * tile.z, dx, dy);
        albedo = mix(albedo, tex.rgb, tex.a);
    }
    albedo *= 0.45;

    float sky = v_sky * v_sky;
    vec3 toCam = normalize(u_camPos.xyz - w);
    vec3 light = u_sunColor.rgb * (u_sunDir.w * clamp(dot(n, u_sunDir.xyz), 0.0, 1.0) * sky);
    light += u_skyAmbient.rgb * (u_misc.z + (1.0 - u_misc.z) * sky);
    vec3 color = albedo * light;
    vec3 h = normalize(u_sunDir.xyz + toCam);
    color += u_sunColor.rgb * (pow(clamp(dot(n, h), 0.0, 1.0), 120.0) * (slope ? 0.1 : 1.5) * u_sunDir.w * sky);

    float facing = clamp(abs(dot(n, toCam)), 0.0, 1.0);
    float fresnel = 0.04 + 0.96 * pow(1.0 - facing, 5.0);
    if (slope) fresnel = min(fresnel, 0.25);
    bool under = u_misc.w > 0.5;
    if (!under) color = mix(color, u_fogColor.rgb * (0.4 + 0.6 * sky), fresnel * 0.35);
    float alpha = mix(0.72, 0.95, fresnel);
    if (!top || slope) alpha = max(alpha, 0.78);
    if (under) alpha = 0.55;

    float camDist = length(w - u_camPos.xyz);
    float fog = clamp((camDist - u_fogColor.w) / max(u_camPos.w - u_fogColor.w, 1.0), 0.0, 1.0);
    color = mix(color, u_fogColor.rgb, fog * fog);
    alpha = mix(alpha, 1.0, fog * fog);
    fragColor = vec4(color, alpha);
}
