#ifndef _HESTIA_SHADOW_HLSL_
#define _HESTIA_SHADOW_HLSL_

cbuffer LightBuffer : register(b4)
{
    float4x4 shadowViewProjections[4];
    float3 lightDirection;
    float lightIntensity;
    float3 lightColor;
    float lightPadding;
    float4 shadowCascadeFarDistances;
    float4 shadowCascadeBlendStarts;
    uint shadowCascadeCount;
    uint shadowCascadeIndex;
    uint2 shadowPadding;
};

Texture2DArray<float> ShadowMap : register(t0, space4);
SamplerComparisonState ShadowComparisonSampler : register(s5);

float4 TransformToShadowClip(float4 worldPosition)
{
    return mul(worldPosition, shadowViewProjections[shadowCascadeIndex]);
}

float SampleShadowCascade(float3 worldPosition, uint cascadeIndex)
{
    // 選んだ区間のライト投影からテクスチャ座標へ変換する
    const float4 clip = mul(float4(worldPosition, 1.0f), shadowViewProjections[cascadeIndex]);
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

float SampleDirectionalShadow(float3 worldPosition)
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

    const float visibility = SampleShadowCascade(worldPosition, cascadeIndex);
    const float blendStart = shadowCascadeBlendStarts[cascadeIndex];
    
    if (viewDepth <= blendStart)
        return visibility;

    // 区間終端の10%で隣のカスケードへ滑らかに移す
    const float blend = saturate((viewDepth - blendStart) /
        (shadowCascadeFarDistances[cascadeIndex] - blendStart));
    if (cascadeIndex + 1 < shadowCascadeCount)
    {
        const float nextVisibility = SampleShadowCascade(worldPosition, cascadeIndex + 1);
        return lerp(visibility, nextVisibility, blend);
    }

    // 最後のカスケードは描画距離の終端で完全に明るくする
    return lerp(visibility, 1.0f, blend);
}

#endif // _HESTIA_SHADOW_HLSL_
