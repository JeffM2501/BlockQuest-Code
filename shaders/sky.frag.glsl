#version 430 core
// Sky gradient + sun disc.
uniform mat4 u_invViewProj;
uniform vec4 u_sunDir;
uniform vec4 u_zenith;
uniform vec4 u_horizon;
uniform vec4 u_ground;

in vec2 v_ndc;
out vec4 fragColor;

void main()
{
    vec4 p = u_invViewProj * vec4(v_ndc, 0.5, 1.0);
    vec3 dir = normalize(p.xyz / p.w);

    float up = dir.y;
    vec3 color = up >= 0.0 ? mix(u_horizon.rgb, u_zenith.rgb, pow(clamp(up, 0.0, 1.0), 0.55))
                           : mix(u_horizon.rgb, u_ground.rgb, clamp(-up * 4.0, 0.0, 1.0));

    float sunDot = clamp(dot(dir, normalize(u_sunDir.xyz)), 0.0, 1.0);
    color += vec3(1.0, 0.9, 0.7) * (pow(sunDot, 900.0) * 18.0 + pow(sunDot, 12.0) * 0.25);
    fragColor = vec4(color, 1.0);
}
