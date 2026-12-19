#version 430 core
// Instanced boxes for remote players.
layout(location = 0) in vec3 i_pos;
layout(location = 1) in vec3 i_normal;
layout(location = 2) in vec4 i_posYaw;
layout(location = 3) in vec4 i_offset;
layout(location = 4) in vec4 i_size;
layout(location = 5) in vec4 i_color;

uniform mat4 u_viewProj;

out vec3 v_world;
out vec3 v_normal;
out vec4 v_color;

void main()
{
    float c = cos(i_posYaw.w);
    float s = sin(i_posYaw.w);
    vec3 local = i_offset.xyz + i_pos * i_size.xyz;
    vec3 rotated = vec3(local.x * c - local.z * s, local.y, local.x * s + local.z * c);
    vec3 n = vec3(i_normal.x * c - i_normal.z * s, i_normal.y, i_normal.x * s + i_normal.z * c);

    v_world = i_posYaw.xyz + rotated;
    gl_Position = u_viewProj * vec4(v_world, 1.0);
    v_normal = n;
    v_color = i_color;
}
