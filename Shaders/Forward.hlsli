#ifndef FORWARD_HLSLI
#define FORWARD_HLSLI

#include "NRI.hlsl"

NRI_RESOURCE(cbuffer, GlobalConstants, b, 0, 0)
{
    float4x4 gWorldToClip;
    float4   gCameraPos;
    float4   gPositionScale;
    float4   gPositionOffset;
    float4   gUvScaleOffset;
    float4   gLightDirection;
};

float3 OctDecode(float2 e)
{
    float3 v = float3(e, 1.0 - abs(e.x) - abs(e.y));
    float  t = saturate(-v.z);
    v.xy += (1.0 - 2.0 * step(0.0, v.xy)) * t;
    return normalize(v);
}

struct Attributes
{
    float4 Position : SV_Position;
    float3 Normal   : NORMAL;
    float4 Tangent  : TANGENT;
    float2 Uv       : TEXCOORD0;
    float4 Color    : COLOR0;
};

#endif
