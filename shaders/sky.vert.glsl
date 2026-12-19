#version 430 core
// Full-screen triangle for the sky pass (no vertex buffer).
out vec2 v_ndc;

void main()
{
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2) * 2.0 - 1.0;
    gl_Position = vec4(p, 0.0, 1.0);
    v_ndc = p;
}
