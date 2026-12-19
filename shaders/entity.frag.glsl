#version 430 core
// Remote player avatars: sun + hemisphere ambient + fog.
uniform vec4 u_sunDir;
uniform vec4 u_sunColor;
uniform vec4 u_skyAmbient;
uniform vec4 u_groundAmbient;
uniform vec4 u_fogColor;
uniform vec4 u_camPos;
uniform vec4 u_highlight;

in vec3 v_world;
in vec3 v_normal;
in vec4 v_color;

out vec4 fragColor;

vec3 hoverGlow(vec3 n, vec3 world, vec3 glowColor)
{
    float facing = clamp(dot(n, normalize(u_camPos.xyz - world)), 0.0, 1.0);
    float rim = 1.0 - facing;
    return glowColor * (0.35 + 1.4 * rim * rim);
}

void main()
{
    vec3 n = normalize(v_normal);
    vec3 albedo = pow(v_color.rgb, vec3(2.2));
    vec3 light = u_sunColor.rgb * (u_sunDir.w * clamp(dot(n, u_sunDir.xyz), 0.0, 1.0));
    light += mix(u_groundAmbient.rgb, u_skyAmbient.rgb, n.y * 0.5 + 0.5);
    vec3 color = albedo * light;
    if (v_color.a > 1.5) color += hoverGlow(n, v_world, u_highlight.rgb);
    float d = length(v_world - u_camPos.xyz);
    float fog = clamp((d - u_fogColor.w) / max(u_camPos.w - u_fogColor.w, 1.0), 0.0, 1.0);
    color = mix(color, u_fogColor.rgb, fog * fog);
    fragColor = vec4(color, 1.0);
}
