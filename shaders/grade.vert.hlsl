// Full-screen triangle for the colour grade pass (no vertex buffer).
struct VSOut
{
    float4 position : SV_Position;
    float2 uv       : TEXCOORD0;
};

VSOut main(uint id : SV_VertexID)
{
    const float2 p = float2((id << 1) & 2, id & 2) * 2.0 - 1.0; // (-1,-1) (3,-1) (-1,3)
    VSOut o;
    o.position = float4(p, 0.0, 1.0);
    o.uv = float2(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5); // texture v runs down
    return o;
}
