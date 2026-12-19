#version 430 core
// Particles fragment shader.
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
uniform vec4 u_misc; // x = 1 lit, y = light count

in vec3 v_world;
in vec4 v_color;
in vec2 v_uv;
in vec2 v_local;
flat in uint v_textured;

out vec4 fragColor;

void main()
{
    vec4 tex;
    if (v_textured != 0u) tex = texture(u_tex, v_uv);
    else
    {
        float r2 = dot(v_local, v_local);
        float a = clamp(1.0 - r2, 0.0, 1.0);
        tex = vec4(1.0, 1.0, 1.0, a * a);
    }
    bool emit = v_color.a < 0.0;
    float alpha = tex.a * abs(v_color.a);
    if (alpha <= 0.002) discard;
    vec3 color = v_color.rgb * tex.rgb;

    float d = length(v_world - u_camPos.xyz);
    float fog = clamp((d - u_fogColor.w) / max(u_camPos.w - u_fogColor.w, 1.0), 0.0, 1.0);
    if (u_misc.x > 0.5 && !emit)
    {
        vec3 light = u_sunColor.rgb * (u_sunDir.w * 0.45) + (u_skyAmbient.rgb + u_groundAmbient.rgb) * 0.5;
        uint count = uint(u_misc.y);
        for (uint li = 0u; li < count; ++li)
        {
            PointLight pl = g_lights[li];
            float dist = length(pl.posRadius.xyz - v_world);
            if (dist >= pl.posRadius.w) continue;
            float ratio = dist / pl.posRadius.w;
            float window = clamp(1.0 - ratio * ratio * ratio * ratio, 0.0, 1.0);
            window *= window;
            light += pl.colorIntensity.rgb * (pl.colorIntensity.w * window / (dist * dist * 0.35 + 1.0));
        }
        color *= light;
        color = mix(color, u_fogColor.rgb, fog * fog);
    }
    else if (emit)
    {
        color = mix(color, u_fogColor.rgb, fog * fog);
    }
    else
    {
        alpha *= 1.0 - fog * fog;
    }
    fragColor = vec4(color * alpha, alpha);
}
