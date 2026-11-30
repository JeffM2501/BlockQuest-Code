// Full-screen triangle for the sky pass (no vertex buffer).
struct VSOut
{
    float4 position : SV_Position;
    float2 ndc      : TEXCOORD0;
};

VSOut main(uint id : SV_VertexID)
{
    const float2 p = float2((id << 1) & 2, id & 2) * 2.0 - 1.0; // (-1,-1) (3,-1) (-1,3)
    VSOut o;
    o.position = float4(p, 0.0, 1.0);
    o.ndc = p;
    return o;
}
