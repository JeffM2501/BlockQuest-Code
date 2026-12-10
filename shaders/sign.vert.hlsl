// Town signposts (docs/TOWNS.md, "Signposts"): one textured quad per board face, built from the
// vertex index (no vertex buffer). The quad is centre +- right +- up; it faces cross(right, up).
// SDL_GPU conventions: vertex uniforms b#/space1 (docs/SHADERS.md).

cbuffer FrameUniforms : register(b0, space1)
{
    float4x4 u_viewProj;
};

cbuffer SignUniforms : register(b1, space1)
{
    float4 u_centre; // xyz
    float4 u_right;  // xyz: half the width, towards the reader's right
    float4 u_up;     // xyz: half the height
};

struct VSOut
{
    float4 position : SV_Position;
    float3 world    : TEXCOORD0;
    float3 normal   : TEXCOORD1;
    float2 uv       : TEXCOORD2;
};

VSOut main(uint id : SV_VertexID)
{
    // Two triangles, counter-clockwise seen from the front: bottom-left, bottom-right, top-right,
    // bottom-left, top-right, top-left.
    const float2 corners[6] = {float2(-1, -1), float2(1, -1), float2(1, 1), float2(-1, -1), float2(1, 1), float2(-1, 1)};
    const float2 c = corners[id];
    VSOut o;
    o.world = u_centre.xyz + u_right.xyz * c.x + u_up.xyz * c.y;
    o.position = mul(u_viewProj, float4(o.world, 1.0));
    o.normal = normalize(cross(u_right.xyz, u_up.xyz));
    o.uv = float2(c.x * 0.5 + 0.5, 0.5 - c.y * 0.5);
    return o;
}
