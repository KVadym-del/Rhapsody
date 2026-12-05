#include "Forward.hlsli"

struct Input
{
    float4 Position : POSITION;
    float2 Normal   : NORMAL;
    float2 Tangent  : TANGENT;
    float2 Uv       : TEXCOORD0;
#ifdef HAS_VERTEX_COLOR
    float4 Color    : COLOR0;
#endif
};

Attributes main(in Input input)
{
    const float3 position = input.Position.xyz * gPositionScale.xyz + gPositionOffset.xyz;

    Attributes output;
    output.Position = mul(gWorldToClip, float4(position, 1.0));
    output.Normal = OctDecode(input.Normal);
    output.Tangent = float4(OctDecode(input.Tangent), input.Position.w * 2.0 - 1.0);
    output.Uv = input.Uv * gUvScaleOffset.xy + gUvScaleOffset.zw;
#ifdef HAS_VERTEX_COLOR
    output.Color = input.Color;
#else
    output.Color = float4(1.0, 1.0, 1.0, 1.0);
#endif
    return output;
}
