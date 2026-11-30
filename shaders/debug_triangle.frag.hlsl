// Stage 0 debug shader: passes the interpolated vertex colour through.
struct PSIn
{
    float4 position : SV_Position;
    float4 color    : TEXCOORD0;
};

float4 main(PSIn i) : SV_Target0
{
    return i.color;
}
