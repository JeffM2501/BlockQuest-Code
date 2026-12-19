#version 430 core
// Game UI: 2D textured triangles in pixels.
layout(location = 0) in vec2 i_pos;
layout(location = 1) in vec2 i_uv;
layout(location = 2) in vec4 i_color; // 0xRRGGBBAA little-endian -> A B G R

uniform vec4 u_viewport; // xy = 2 / framebuffer size in pixels

out vec2 v_uv;
out vec4 v_color;

void main()
{
    gl_Position = vec4(i_pos.x * u_viewport.x - 1.0, 1.0 - i_pos.y * u_viewport.y, 0.0, 1.0);
    v_uv = i_uv;
    v_color = i_color.abgr;
}
