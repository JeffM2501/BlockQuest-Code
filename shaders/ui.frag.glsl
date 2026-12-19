#version 430 core
// Game UI: atlas sample times the vertex colour (straight alpha).
uniform sampler2D u_atlas;

in vec2 v_uv;
in vec4 v_color;
out vec4 fragColor;

void main()
{
    fragColor = texture(u_atlas, v_uv) * v_color;
}
