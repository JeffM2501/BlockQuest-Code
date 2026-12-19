#version 430 core
// Voxel chunk vertex shader. Decodes the 8-byte packed vertex from bq/mesh/ChunkMesher.h.
layout(location = 0) in uvec2 i_packed;

uniform mat4 u_viewProj;
uniform vec4 u_chunkOrigin;
uniform vec4 u_jiggleCentre;
uniform vec4 u_jiggleScale;

out vec3 v_world;
out vec3 v_normal;
out float v_ao;
out float v_sky;
flat out uint v_material;
flat out uint v_normalIdx;
flat out uint v_topCross;
out vec2 v_spriteUV;
flat out float v_waterTop;

const float S = 0.70710678;
const vec3 kNormals[10] = vec3[10](
    vec3(1, 0, 0), vec3(-1, 0, 0), vec3(0, 1, 0), vec3(0, -1, 0), vec3(0, 0, 1), vec3(0, 0, -1),
    vec3(S, S, 0), vec3(-S, S, 0), vec3(0, S, S), vec3(0, S, -S)
);

void main()
{
    uint a = i_packed.x;
    uint b = i_packed.y;
    vec3 local = vec3(a & 511u, (a >> 9) & 511u, (a >> 18) & 511u) * 0.125;

    v_world = u_chunkOrigin.xyz + local;
    uint ni = min((a >> 27) & 15u, 9u);
    v_normal = kNormals[ni];

    vec3 placed = v_world;
    if (u_jiggleCentre.w > 0.5 && ni < 6u && ((b >> 21) & 1u) == 0u && (b & 0xFFFu) == uint(u_jiggleScale.w + 0.5))
    {
        uint d = ni / 2u;
        vec3 u = vec3(0.0);
        vec3 v = vec3(0.0);
        u[(d + 1u) % 3u] = 1.0;
        v[(d + 2u) % 3u] = 1.0;
        float cu = ((b >> 22) & 1u) != 0u ? -0.5 : 0.5;
        float cv = ((b >> 23) & 1u) != 0u ? -0.5 : 0.5;
        vec3 centre = v_world - v_normal * 0.5 + u * cu + v * cv;
        vec3 off = abs(centre - u_jiggleCentre.xyz);
        if (max(off.x, max(off.y, off.z)) < 0.01)
            placed = centre + (v_world - centre) * u_jiggleScale.xyz;
    }

    gl_Position = u_viewProj * vec4(placed, 1.0);
    v_material = b & 0xFFFu;
    v_sky = float((b >> 12) & 15u) / 15.0;
    v_ao = float((b >> 16) & 3u) / 3.0;
    v_normalIdx = ni;
    v_topCross = (b >> 18) & 15u;
    v_spriteUV = vec2((b >> 22) & 1u, (b >> 23) & 1u);
    uint wet = (b >> 24) & 255u;
    v_waterTop = wet == 0u ? -1.0e6 : u_chunkOrigin.y + float(wet - 1u) * 0.25;
}
