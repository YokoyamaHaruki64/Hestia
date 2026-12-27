#ifndef _HESTIA_COMMON_HLSL_
#define _HESTIA_COMMON_HLSL_

// 物体ごとのデータ（Instances）を使う .matsh 用の関数
#include "GBuffer.hlsl"

#ifdef HESTIA_MOTION_VECTOR
// 前フレームの World 行列。Instances と同じ番号で引く
struct _HestiaPreviousWorld
{
    row_major float4x4 worldMatrix;
};
StructuredBuffer<_HestiaPreviousWorld> _HestiaPreviousWorlds : register(t1);
static float4 __hestia_previousWorld;   // 今の頂点の、前フレームでの位置
#endif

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

// 頂点座標は TransformLocalToWorld と TransformWorldToClip を組で使って求める。
// GBuffer の Pass では、この 2 つの関数が前フレームの座標も求めて Motion Vector に使う
float4 TransformLocalToWorld(float3 localPosition)
{
#ifdef HESTIA_MOTION_VECTOR
    __hestia_previousWorld = mul(float4(localPosition, 1.0f), _HestiaPreviousWorlds[__hestia_instanceID].worldMatrix);
#endif
    return mul(float4(localPosition, 1.0f), GetWorldMatrix());
}

float4 TransformWorldToClip(float4 worldPosition)
{
    const float4 clip = mul(worldPosition, viewProjection);
#ifdef HESTIA_MOTION_VECTOR
    __hestia.currentClip = clip;
    __hestia.previousClip = mul(__hestia_previousWorld, previousViewProjection);
#endif
    return clip;
}

// 頂点をワールド空間で変形したとき（風揺れなど）、前フレームの変形量を渡す
void OffsetPreviousWorld(float3 offset)
{
#ifdef HESTIA_MOTION_VECTOR
    __hestia_previousWorld.xyz += offset;
#endif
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
