// Primitive models (Stage 7, docs/MODELS_AND_ANIMATION.md, docs/SHADERS.md). Vertex buffer 0: the
// unit mesh of one primitive (position, normal, face uv, face index). Buffer 1 (per instance,
// bq/model/ModelDraw.h ModelInstance): world matrix rows, six face colours, face texture info.
// SDL_GPU conventions: vertex uniforms b#/space1, vertex storage buffers t#/space0.

cbuffer FrameUniforms : register(b0, space1)
{
    float4x4 u_viewProj;
};

// {u0, v0, du, dv} per textured face, 6 per textured instance (ByteAddressBuffer: see the voxel
// shader for why).
ByteAddressBuffer g_faceRects : register(t0, space0);

struct VSIn
{
    float3 pos    : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float2 uv     : TEXCOORD2;
    uint   face   : TEXCOORD3;
    float4 row0   : TEXCOORD4;
    float4 row1   : TEXCOORD5;
    float4 row2   : TEXCOORD6;
    uint4  colA   : TEXCOORD7; // faces 0..3
    uint4  colB   : TEXCOORD8; // faces 4, 5, texBase, texFlags
};

struct VSOut
{
    float4 position : SV_Position;
    float3 world    : TEXCOORD0;
    float3 normal   : TEXCOORD1;
    float4 color    : TEXCOORD2;
    float2 uv       : TEXCOORD3;
    nointerpolation uint textured : TEXCOORD4; // bit 0 textured, bit 1 hover highlight
};

float4 unpackColor(uint c)
{
    return float4((c >> 24) & 255u, (c >> 16) & 255u, (c >> 8) & 255u, c & 255u) / 255.0;
}

VSOut main(VSIn i)
{
    const float3x4 m = float3x4(i.row0, i.row1, i.row2);
    VSOut o;
    o.world = mul(m, float4(i.pos, 1.0));
    o.position = mul(u_viewProj, float4(o.world, 1.0));
    // Normals through the cofactor matrix: right under non-uniform scale.
    const float3 a = float3(i.row0.x, i.row1.x, i.row2.x);
    const float3 b = float3(i.row0.y, i.row1.y, i.row2.y);
    const float3 c = float3(i.row0.z, i.row1.z, i.row2.z);
    o.normal = cross(b, c) * i.normal.x + cross(c, a) * i.normal.y + cross(a, b) * i.normal.z;

    uint col = i.colA.x;
    if (i.face == 1u) col = i.colA.y;
    else if (i.face == 2u) col = i.colA.z;
    else if (i.face == 3u) col = i.colA.w;
    else if (i.face == 4u) col = i.colB.x;
    else if (i.face == 5u) col = i.colB.y;
    o.color = unpackColor(col);

    const uint flags = i.colB.w;
    const bool textured = ((flags >> i.face) & 1u) != 0u;
    const uint composite = ((flags >> (25u + i.face)) & 1u) << 2u; // bits 25..30 = model::kTexFlagCompositeBase
    o.textured = (textured ? 1u : 0u) | (((flags >> 24u) & 1u) << 1u) | composite; // bit 24 = model::kTexFlagHighlight
    o.uv = float2(0.0, 0.0);
    if (textured)
    {
        const uint rot = (flags >> (8u + 2u * i.face)) & 3u;
        float2 uv = i.uv;
        if (rot == 1u) uv = float2(1.0 - i.uv.y, i.uv.x);
        else if (rot == 2u) uv = 1.0 - i.uv;
        else if (rot == 3u) uv = float2(i.uv.y, 1.0 - i.uv.x);
        const float4 r = asfloat(g_faceRects.Load4((i.colB.z + i.face) * 16u));
        o.uv = r.xy + uv * r.zw;
    }
    return o;
}
