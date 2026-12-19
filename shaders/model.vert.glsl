#version 430 core
// Primitive models.
layout(location = 0) in vec3 i_pos;
layout(location = 1) in vec3 i_normal;
layout(location = 2) in vec2 i_uv;
layout(location = 3) in uint i_face;
layout(location = 4) in vec4 i_row0;
layout(location = 5) in vec4 i_row1;
layout(location = 6) in vec4 i_row2;
layout(location = 7) in uvec4 i_colA;
layout(location = 8) in uvec4 i_colB;

uniform mat4 u_viewProj;

layout(std430, binding = 0) readonly buffer FaceRectsBuf { vec4 g_faceRects[]; };

out vec3 v_world;
out vec3 v_normal;
out vec4 v_color;
out vec2 v_uv;
flat out uint v_textured;

vec4 unpackColor(uint c)
{
    return vec4((c >> 24) & 255u, (c >> 16) & 255u, (c >> 8) & 255u, c & 255u) / 255.0;
}

void main()
{
    vec4 p = vec4(i_pos, 1.0);
    v_world = vec3(dot(i_row0, p), dot(i_row1, p), dot(i_row2, p));
    gl_Position = u_viewProj * vec4(v_world, 1.0);

    vec3 a = vec3(i_row0.x, i_row1.x, i_row2.x);
    vec3 b = vec3(i_row0.y, i_row1.y, i_row2.y);
    vec3 c = vec3(i_row0.z, i_row1.z, i_row2.z);
    v_normal = cross(b, c) * i_normal.x + cross(c, a) * i_normal.y + cross(a, b) * i_normal.z;

    uint col = i_colA.x;
    if (i_face == 1u) col = i_colA.y;
    else if (i_face == 2u) col = i_colA.z;
    else if (i_face == 3u) col = i_colA.w;
    else if (i_face == 4u) col = i_colB.x;
    else if (i_face == 5u) col = i_colB.y;
    v_color = unpackColor(col);

    uint flags = i_colB.w;
    bool textured = ((flags >> i_face) & 1u) != 0u;
    uint composite = ((flags >> (25u + i_face)) & 1u) << 2u;
    v_textured = (textured ? 1u : 0u) | (((flags >> 24u) & 1u) << 1u) | composite;
    v_uv = vec2(0.0);
    if (textured)
    {
        uint rot = (flags >> (8u + 2u * i_face)) & 3u;
        vec2 uv = i_uv;
        if (rot == 1u) uv = vec2(1.0 - i_uv.y, i_uv.x);
        else if (rot == 2u) uv = 1.0 - i_uv;
        else if (rot == 3u) uv = vec2(i_uv.y, 1.0 - i_uv.x);
        vec4 r = g_faceRects[i_colB.z + i_face];
        v_uv = r.xy + uv * r.zw;
    }
}
