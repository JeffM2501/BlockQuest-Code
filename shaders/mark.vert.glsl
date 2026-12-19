#version 430 core
// World marks: ImGui-built 2D triangles in pixels with reversed-Z depth.
layout(location = 0) in vec3 i_pos;
layout(location = 1) in vec2 i_uv;
layout(location = 2) in vec4 i_color;

uniform vec4 u_viewport; // xy = 2 / framebuffer size in pixels

out vec2 v_uv;
out vec4 v_color;

void main()
{
    gl_Position = vec4(i_pos.x * u_viewport.x - 1.0, 1.0 - i_pos.y * u_viewport.y, i_pos.z, 1.0);
    v_uv = i_uv;
    v_color = i_color;
}
