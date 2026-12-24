#ifndef _HESTIA_COMMON_HLSL_
#define _HESTIA_COMMON_HLSL_

// 物体ごとのデータ（Instances）を使う .matsh 用の関数
#include "Core.hlsl"


struct PSInput_Default
{
    float4 position : SV_POSITION;
    float3 worldPos : POSITION;
    float2 uv       : TEXCOORD0;
    float3 normal   : NORMAL;
    float4 tangent  : TANGENT;
    float4 color    : COLOR;
};

struct PSInput_Sprite
{
    float4 position : SV_POSITION;
    float2 uv       : TEXCOORD0;
    float4 color    : COLOR;
};

#define FETCH_INSTANCE_DATA() (Instances[__hestia_instanceID])

float4x4 GetWorldMatrix()
{
    return Instances[__hestia_instanceID].worldMatrix;
}

float4 TransformLocalToWorld(float3 localPosition)
{
    return mul(float4(localPosition, 1.0f), GetWorldMatrix());
}

float3 TransformLocalNormalToWorld(float3 localNormal)
{
    const float4x4 m = GetWorldMatrix();
    const float3 axisX = m[0].xyz;
    const float3 axisY = m[1].xyz;
    const float3 axisZ = m[2].xyz;
    const float3 adjX = cross(axisY, axisZ);
    const float3x3 cofactors = float3x3(adjX, cross(axisZ, axisX), cross(axisX, axisY));
    const float orientation = dot(axisX, adjX) < 0.0f ? -1.0f : 1.0f;
    return mul(localNormal, cofactors) * orientation;
}

#endif // _HESTIA_COMMON_HLSL_
