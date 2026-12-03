// Game UI (Stage 6B, docs/GAME_UI.md): 2D textured triangles in pixels. One atlas holds the UI
// images and the font glyphs; vertex colours tint them (glyphs are white with alpha).
cbuffer UiUniforms : register(b0, space1)
{
    float4 u_viewport; // xy = 2 / framebuffer size in pixels
};

struct VSIn
{
    float2 pos   : TEXCOORD0;
    float2 uv    : TEXCOORD1;
    float4 color : TEXCOORD2; // bytes R G B A packed as 0xRRGGBBAA, read little-endian (A B G R)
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
    o.position = float4(i.pos.x * u_viewport.x - 1.0, 1.0 - i.pos.y * u_viewport.y, 0.0, 1.0);
    o.uv = i.uv;
    o.color = i.color.wzyx;
    return o;
}
