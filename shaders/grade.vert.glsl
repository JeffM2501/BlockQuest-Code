#version 430 core
// Full-screen triangle for the colour grade pass (no vertex buffer).
out vec2 v_uv;

void main()
{
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2) * 2.0 - 1.0;
    gl_Position = vec4(p, 0.0, 1.0);
    v_uv = p * 0.5 + 0.5; // OpenGL FBO texture v=0 is bottom
}
