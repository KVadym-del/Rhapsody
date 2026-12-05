#include "Forward.hlsli"

float4 main(in Attributes input) : SV_Target
{
    const float3 normal = normalize(input.Normal);

    const float2 cell = floor(input.Uv * 8.0);
    const float  checker = frac((cell.x + cell.y) * 0.5) * 2.0;
    const float3 albedo = input.Color.rgb * lerp(0.8, 1.0, checker);

    const float diffuse = saturate(dot(normal, gLightDirection.xyz));
    const float sky = normal.y * 0.5 + 0.5;

    return float4(albedo * (0.15 + 0.15 * sky + 0.7 * diffuse), 1.0);
}
