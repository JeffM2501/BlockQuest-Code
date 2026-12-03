// Game UI: atlas sample times the vertex colour (straight alpha).
Texture2D<float4> u_atlas : register(t0, space2);
SamplerState u_sampler : register(s0, space2);

struct PSIn
{
    float4 position : SV_Position;
    float2 uv       : TEXCOORD0;
    float4 color    : TEXCOORD1;
};

float4 main(PSIn i) : SV_Target
{
    return u_atlas.Sample(u_sampler, i.uv) * i.color;
}
