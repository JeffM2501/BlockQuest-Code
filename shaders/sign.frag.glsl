#version 430 core
// Town signposts & Bazaar goods cards fragment shader.
uniform sampler2D u_tex;

struct PointLight
{
    vec4 posRadius;
    vec4 colorIntensity;
};

layout(std430, binding = 2) readonly buffer LightsBuf { PointLight g_lights[]; };

uniform vec4 u_sunDir;
uniform vec4 u_sunColor;
uniform vec4 u_skyAmbient;
uniform vec4 u_groundAmbient;
uniform vec4 u_fogColor;
uniform vec4 u_camPos;
uniform vec4 u_misc; // y = light count

in vec3 v_world;
in vec3 v_normal;
in vec2 v_uv;

out vec4 fragColor;

void main()
{
    vec4 texel = texture(u_tex, v_uv);
    if (texel.a < 0.5) discard;
    vec3 albedo = texel.rgb;
    vec3 n = normalize(v_normal);
    vec3 light = u_sunColor.rgb * (u_sunDir.w * clamp(dot(n, u_sunDir.xyz), 0.0, 1.0));
    light += mix(u_groundAmbient.rgb, u_skyAmbient.rgb, n.y * 0.5 + 0.5);
    uint count = uint(u_misc.y);
    for (uint li = 0u; li < count; ++li)
    {
        PointLight pl = g_lights[li];
        vec3 toLight = pl.posRadius.xyz - v_world;
        float dist = length(toLight);
        if (dist >= pl.posRadius.w) continue;
        float ratio = dist / pl.posRadius.w;
        float window = clamp(1.0 - ratio * ratio * ratio * ratio, 0.0, 1.0);
        window *= window;
        float facing = clamp(dot(n, toLight / max(dist, 0.001)), 0.0, 1.0);
        light += pl.colorIntensity.rgb * (pl.colorIntensity.w * window * facing / (dist * dist * 0.35 + 1.0));
    }
    vec3 color = albedo * light;
    float d = length(v_world - u_camPos.xyz);
    float fog = clamp((d - u_fogColor.w) / max(u_camPos.w - u_fogColor.w, 1.0), 0.0, 1.0);
    color = mix(color, u_fogColor.rgb, fog * fog);
    fragColor = vec4(color, 1.0);
}
