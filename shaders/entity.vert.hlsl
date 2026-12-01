// Instanced boxes for remote players (Stage 2 placeholder avatars: body + head + facing nub).
// Vertex buffer 0: unit cube (-0.5..0.5) position + normal. Buffer 1 (per instance): entity feet
// position + yaw, part offset (local, metres), part size, colour.

cbuffer FrameUniforms : register(b0, space1)
{
    float4x4 u_viewProj;
};

struct VSIn
{
    float3 pos     : TEXCOORD0;
    float3 normal  : TEXCOORD1;
    float4 posYaw  : TEXCOORD2;
    float4 offset  : TEXCOORD3;
    float4 size    : TEXCOORD4;
    float4 color   : TEXCOORD5;
};

struct VSOut
{
    float4 position : SV_Position;
    float3 world    : TEXCOORD0;
    float3 normal   : TEXCOORD1;
    float4 color    : TEXCOORD2;
};

VSOut main(VSIn i)
{
    // Yaw 0 faces north (-Z); positive yaw turns toward +X (same convention as the controller).
    const float c = cos(i.posYaw.w), s = sin(i.posYaw.w);
    const float3 local = i.offset.xyz + i.pos * i.size.xyz;
    const float3 rotated = float3(local.x * c - local.z * s, local.y, local.x * s + local.z * c);
    const float3 n = float3(i.normal.x * c - i.normal.z * s, i.normal.y, i.normal.x * s + i.normal.z * c);

    VSOut o;
    o.world = i.posYaw.xyz + rotated;
    o.position = mul(u_viewProj, float4(o.world, 1.0));
    o.normal = n;
    o.color = i.color;
    return o;
}
