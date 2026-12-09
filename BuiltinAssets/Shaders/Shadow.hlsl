#ifndef _HESTIA_SHADOW_HLSL_
#define _HESTIA_SHADOW_HLSL_

cbuffer LightBuffer : register(b4)
{
    float4x4 shadowViewProjection;
    float3 lightDirection;
    float lightIntensity;
    float3 lightColor;
    uint shadowCascadeCount;
};

Texture2DArray<float> ShadowMap : register(t0, space4);

float4 TransformToShadowClip(float4 worldPosition)
{
    return mul(worldPosition, shadowViewProjection);
}

float SampleDirectionalShadow(float3 worldPosition)
{
    if (shadowCascadeCount == 0)
        return 1.0f;

    // 光源のクリップ座標から、上端が 0 のテクスチャ座標に変換する
    const float4 clip = TransformToShadowClip(float4(worldPosition, 1.0f));
    const float3 ndc = clip.xyz / clip.w;
    const float2 uv = ndc.xy * float2(0.5f, -0.5f) + 0.5f;
    if (any(uv < 0.0f) || any(uv > 1.0f) || ndc.z < 0.0f || ndc.z > 1.0f)
        return 1.0f;

    // 単一の深度比較にバイアスを入れ、自分自身の深度との誤差を吸収する
    const float depthBias = 0.0005f;
    const float casterDepth = ShadowMap.SampleLevel(ClampPointSampler, float3(uv, 0.0f), 0.0f);
    return ndc.z - depthBias <= casterDepth ? 1.0f : 0.0f;
}

#endif // _HESTIA_SHADOW_HLSL_
