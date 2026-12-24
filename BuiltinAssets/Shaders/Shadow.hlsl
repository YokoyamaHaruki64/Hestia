#ifndef _HESTIA_SHADOW_HLSL_
#define _HESTIA_SHADOW_HLSL_

#include "Core.hlsl"

cbuffer LightBuffer : register(b2)
{
    float4x4 shadowViewProjections[4];
    float3 lightDirection;
    float lightIntensity;
    float3 lightColor;
    float lightPadding;
    float4 shadowCascadeFarDistances;
    float4 shadowCascadeBlendStarts;
    float4 shadowCascadeWorldTexelSizes;
    uint shadowCascadeCount;
    uint shadowCascadeIndex;
    uint shadowMapIndex;
    uint shadowPadding;
};

#define ShadowMap GetTexture2DArrayFloat(shadowMapIndex)
SamplerComparisonState ShadowComparisonSampler : register(s5);

float4 TransformToShadowClip(float4 worldPosition)
{
    return mul(worldPosition, shadowViewProjections[shadowCascadeIndex]);
}

float SampleShadowCascade(float3 worldPosition, float3 normalOffsetPerTexel, uint cascadeIndex)
{
    // カスケードのテクセル幅に合わせて、受け側のサンプル位置だけをずらす
    const float3 samplePosition = worldPosition + normalOffsetPerTexel * shadowCascadeWorldTexelSizes[cascadeIndex];
    const float4 clip = mul(float4(samplePosition, 1.0f), shadowViewProjections[cascadeIndex]);
    const float3 ndc = clip.xyz / clip.w;
    const float2 uv = ndc.xy * float2(0.5f, -0.5f) + 0.5f;
    if (any(uv < 0.0f) || any(uv > 1.0f) || ndc.z < 0.0f || ndc.z > 1.0f)
        return 1.0f;

    // 小さな固定バイアスを適用した深度で、同じスライスの3×3テクセルを比較する
    const float depthBias = 0.0002f;
    const float comparisonDepth = ndc.z - depthBias;
    const float3 shadowLocation = float3(uv, cascadeIndex);
    float visibility = 0.0f;
    [unroll]
    for (int y = -1; y <= 1; ++y)
    {
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            visibility += ShadowMap.SampleCmpLevelZero(
                ShadowComparisonSampler, shadowLocation, comparisonDepth, int2(x, y));
        }
    }
    return visibility / 9.0f;
}

// worldNormal には法線マップ適用前の単位ワールド法線を渡す
float SampleDirectionalShadow(float3 worldPosition, float3 worldNormal)
{
    if (shadowCascadeCount == 0)
        return 1.0f;

    // カメラ空間の深度から影の区間を選び、描画範囲の外では影を消す
    const float viewDepth = mul(float4(worldPosition, 1.0f), view).z;
    if (viewDepth > shadowCascadeFarDistances[shadowCascadeCount - 1])
        return 1.0f;
    uint cascadeIndex = 0;
    while (cascadeIndex + 1 < shadowCascadeCount && viewDepth > shadowCascadeFarDistances[cascadeIndex])
        ++cascadeIndex;

    // 光が面をかすめるほど、受け面の法線方向へのオフセットを大きくする
    const float maxNormalBiasTexels = 0.5f;
    const float nDotL = dot(worldNormal, -lightDirection);
    const float normalBiasTexels = maxNormalBiasTexels * sqrt(saturate(1.0f - nDotL * nDotL));
    const float3 normalOffsetPerTexel = worldNormal * normalBiasTexels;
    const float visibility = SampleShadowCascade(worldPosition, normalOffsetPerTexel, cascadeIndex);
    const float blendStart = shadowCascadeBlendStarts[cascadeIndex];
    
    if (viewDepth <= blendStart)
        return visibility;

    // 区間終端の10%で隣のカスケードへ滑らかに移す
    const float blend = saturate((viewDepth - blendStart) /
        (shadowCascadeFarDistances[cascadeIndex] - blendStart));
    if (cascadeIndex + 1 < shadowCascadeCount)
    {
        const float nextVisibility = SampleShadowCascade(worldPosition, normalOffsetPerTexel, cascadeIndex + 1);
        return lerp(visibility, nextVisibility, blend);
    }

    // 最後のカスケードは描画距離の終端で完全に明るくする
    return lerp(visibility, 1.0f, blend);
}

#endif // _HESTIA_SHADOW_HLSL_
