// World marks (docs/GAME_UI.md, "World marks"): ImGui-built 2D triangles in pixels, each vertex
// with the reversed-Z depth of the world point it marks, so the scene's depth buffer hides them.
// Drawn with ui.frag (ImGui's font texture times the vertex colour).
cbuffer MarkUniforms : register(b0, space1)
{
    float4 u_viewport; // xy = 2 / framebuffer size in pixels
};

struct VSIn
{
    float3 pos   : TEXCOORD0; // xy pixels, z depth
    float2 uv    : TEXCOORD1;
    float4 color : TEXCOORD2; // ImGui's IM_COL32: bytes R G B A in memory
};

struct VSOut
{
    float4 position : SV_Position;
    float2 uv       : TEXCOORD0;
    float4 color    : TEXCOORD1;
};

VSOut main(VSIn i)
{
    VSOut o;
    o.position = float4(i.pos.x * u_viewport.x - 1.0, 1.0 - i.pos.y * u_viewport.y, i.pos.z, 1.0);
    o.uv = i.uv;
    o.color = i.color;
    return o;
}
