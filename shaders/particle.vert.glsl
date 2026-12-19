#version 430 core
// Particles: one quad per instance, built from gl_VertexID (6 vertices).
layout(location = 0) in vec4 i_posSize;
layout(location = 1) in vec4 i_color;
layout(location = 2) in vec4 i_uv;
layout(location = 3) in vec4 i_axisRot;

uniform mat4 u_viewProj;
uniform vec4 u_camPos;

out vec3 v_world;
out vec4 v_color;
out vec2 v_uv;
out vec2 v_local;
flat out uint v_textured;

const vec2 kCorners[6] = vec2[6](
    vec2(-1.0, -1.0), vec2(1.0, -1.0), vec2(1.0, 1.0),
    vec2(-1.0, -1.0), vec2(1.0, 1.0), vec2(-1.0, 1.0)
);

void main()
{
    vec2 c = kCorners[gl_VertexID % 6];
    vec3 p = i_posSize.xyz;
    float halfSize = i_posSize.w * 0.5;
    vec3 toCam = u_camPos.xyz - p;
    float dist = max(length(toCam), 1e-3);
    vec3 f = toCam / dist;

    vec3 world;
    vec3 axis = i_axisRot.xyz;
    if (dot(axis, axis) > 1e-8)
    {
        vec3 side = cross(axis, f);
        float sl = length(side);
        side = sl > 1e-5 ? side / sl : vec3(1.0, 0.0, 0.0);
        world = p + side * (halfSize * c.x) + axis * (0.5 * c.y);
    }
    else
    {
        vec3 upRef = abs(f.y) > 0.99 ? vec3(0.0, 0.0, 1.0) : vec3(0.0, 1.0, 0.0);
        vec3 right = normalize(cross(upRef, f));
        vec3 up = cross(f, right);
        float sn = sin(i_axisRot.w);
        float cs = cos(i_axisRot.w);
        vec3 r = right * cs + up * sn;
        vec3 u = up * cs - right * sn;
        world = p + (r * c.x + u * c.y) * halfSize;
    }

    v_world = world;
    gl_Position = u_viewProj * vec4(world, 1.0);
    v_color = i_color;
    v_color.a *= clamp((dist - 0.35) / 1.2, 0.0, 1.0);
    v_uv = mix(i_uv.xy, i_uv.zw, vec2(c.x * 0.5 + 0.5, 0.5 - c.y * 0.5));
    v_local = c;
    v_textured = i_uv.z > 0.0 ? 1u : 0u;
}
