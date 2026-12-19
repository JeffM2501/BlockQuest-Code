#version 430 core
// Town signposts: one textured quad per board face, built from gl_VertexID.
uniform mat4 u_viewProj;
uniform vec4 u_centre;
uniform vec4 u_right;
uniform vec4 u_up;

out vec3 v_world;
out vec3 v_normal;
out vec2 v_uv;

const vec2 kCorners[6] = vec2[6](
    vec2(-1, -1), vec2(1, -1), vec2(1, 1),
    vec2(-1, -1), vec2(1, 1), vec2(-1, 1)
);

void main()
{
    vec2 c = kCorners[gl_VertexID % 6];
    v_world = u_centre.xyz + u_right.xyz * c.x + u_up.xyz * c.y;
    gl_Position = u_viewProj * vec4(v_world, 1.0);
    v_normal = normalize(cross(u_right.xyz, u_up.xyz));
    v_uv = vec2(c.x * 0.5 + 0.5, 0.5 - c.y * 0.5);
}
