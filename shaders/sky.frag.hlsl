// Sky gradient + sun disc. The direction comes from the inverse of the rotation-only view-projection.
cbuffer SkyUniforms : register(b0, space3)
{
    float4x4 u_invViewProj; // inverse(proj * rotation-only view)
    float4 u_sunDir;        // xyz towards the sun
    float4 u_zenith;        // rgb
    float4 u_horizon;       // rgb (also the fog colour)
    float4 u_ground;        // rgb below the horizon
};

struct PSIn
{
    float4 position : SV_Position;
    float2 ndc      : TEXCOORD0;
};

float3 tonemap(float3 c)
{
    c = saturate((c * (2.51 * c + 0.03)) / (c * (2.43 * c + 0.59) + 0.14));
    return pow(c, 1.0 / 2.2);
}

float4 main(PSIn i) : SV_Target0
{
    const float4 p = mul(u_invViewProj, float4(i.ndc, 0.5, 1.0));
    const float3 dir = normalize(p.xyz / p.w);

    const float up = dir.y;
    float3 color = up >= 0.0 ? lerp(u_horizon.rgb, u_zenith.rgb, pow(saturate(up), 0.55))
                             : lerp(u_horizon.rgb, u_ground.rgb, saturate(-up * 4.0));

    const float sunDot = saturate(dot(dir, normalize(u_sunDir.xyz)));
    color += float3(1.0, 0.9, 0.7) * (pow(sunDot, 900.0) * 18.0 + pow(sunDot, 12.0) * 0.25);
    return float4(tonemap(color), 1.0);
}
