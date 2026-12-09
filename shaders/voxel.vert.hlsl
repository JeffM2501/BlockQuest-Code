// Voxel chunk vertex shader. Decodes the 8-byte packed vertex from bq/mesh/ChunkMesher.h:
//   a: x(9) y(9) z(9) in 1/8 m (chunk-local), normal index(4)
//   b: material(12) sky(4) ao(2) topHeight(3) cross(1) uv(2) waterTop(8)
// SDL_GPU conventions: vertex uniforms in space1 (see docs/SHADERS.md).

cbuffer FrameUniforms : register(b0, space1)
{
    float4x4 u_viewProj;
};

cbuffer DrawUniforms : register(b1, space1)
{
    float4 u_chunkOrigin; // xyz world origin of the chunk
    // The gather node being harvested jiggles: xyz its cell's centre, w > 0.5 when one does;
    // its faces are scaled by u_jiggleScale.xyz (>= 1, so no gaps open) about that centre.
    // u_jiggleScale.w is its material. Only full-cube gather faces carry the corner bits used here.
    float4 u_jiggleCentre;
    float4 u_jiggleScale;
};

struct VSIn
{
    uint2 packed : TEXCOORD0;
};

struct VSOut
{
    float4 position : SV_Position;
    float3 world    : TEXCOORD0;
    float3 normal   : TEXCOORD1;
    float  ao       : TEXCOORD2;
    float  sky      : TEXCOORD3;
    nointerpolation uint material : TEXCOORD4;
    nointerpolation uint normalIdx : TEXCOORD5;
    nointerpolation uint topCross  : TEXCOORD6; // topHeight quarters | cross << 3
    float2 spriteUV : TEXCOORD7;
    nointerpolation float waterTop : TEXCOORD8; // world Y of the water over this face (very low = dry)
};

static const float S = 0.70710678;
static const float3 kNormals[10] = {
    float3(1, 0, 0), float3(-1, 0, 0), float3(0, 1, 0), float3(0, -1, 0), float3(0, 0, 1), float3(0, 0, -1),
    float3(S, S, 0), float3(-S, S, 0), float3(0, S, S), float3(0, S, -S)
};

VSOut main(VSIn i)
{
    const uint a = i.packed.x;
    const uint b = i.packed.y;
    const float3 local = float3(a & 511u, (a >> 9) & 511u, (a >> 18) & 511u) * 0.125;

    VSOut o;
    o.world = u_chunkOrigin.xyz + local;
    o.normal = kNormals[min((a >> 27) & 15u, 9u)];
    // Textures, lighting and the hover glow use the resting position (o.world); only the
    // drawn position moves, so the jiggling node's texture stays put on its faces.
    float3 placed = o.world;
    const uint ni = (a >> 27) & 15u;
    if (u_jiggleCentre.w > 0.5 && ni < 6u && ((b >> 21) & 1u) == 0u && (b & 0xFFFu) == uint(u_jiggleScale.w + 0.5))
    {
        // The vertex's cell: back half a metre along the normal, then to the middle along the
        // face's two axes, using the corner bits (1 = the vertex is on that axis's far side).
        const uint d = ni / 2u;
        float3 u = 0.0, v = 0.0;
        u[(d + 1u) % 3u] = 1.0;
        v[(d + 2u) % 3u] = 1.0;
        const float cu = ((b >> 22) & 1u) != 0u ? -0.5 : 0.5;
        const float cv = ((b >> 23) & 1u) != 0u ? -0.5 : 0.5;
        const float3 centre = o.world - o.normal * 0.5 + u * cu + v * cv;
        const float3 off = abs(centre - u_jiggleCentre.xyz);
        if (max(off.x, max(off.y, off.z)) < 0.01)
            placed = centre + (o.world - centre) * u_jiggleScale.xyz;
    }
    o.position = mul(u_viewProj, float4(placed, 1.0));
    o.material = b & 0xFFFu;
    o.sky = float((b >> 12) & 15u) / 15.0;
    o.ao = float((b >> 16) & 3u) / 3.0;
    o.normalIdx = min((a >> 27) & 15u, 9u);
    o.topCross = (b >> 18) & 15u;
    o.spriteUV = float2((b >> 22) & 1u, (b >> 23) & 1u);
    const uint wet = (b >> 24) & 255u;
    o.waterTop = wet == 0u ? -1.0e6 : u_chunkOrigin.y + float(wet - 1u) * 0.25;
    return o;
}
