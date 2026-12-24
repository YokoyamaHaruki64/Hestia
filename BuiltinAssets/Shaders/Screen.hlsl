#ifndef _HESTIA_SCREEN_HLSL_
#define _HESTIA_SCREEN_HLSL_

#include "GBuffer.hlsl"

// 画面のテクスチャを読む関数。CS では Sample を使えないので、代わりにこれを使う

float4 SampleScreen(Texture2D source, float2 uv)
{
    return source.SampleLevel(ClampLinearSampler, uv, 0);
}

// 深度のように、隣と混ぜると存在しない値ができるものを読む
float4 SampleScreenPoint(Texture2D source, float2 uv)
{
    return source.SampleLevel(ClampPointSampler, uv, 0);
}

float2 GetTexelSize(Texture2D source)
{
    float2 size;
    source.GetDimensions(size.x, size.y);
    return 1.0f / size;
}

float3 LinearToSRGB(float3 color)
{
    return select(color <= 0.0031308f, color * 12.92f, 1.055f * pow(max(color, 0.0f), 1.0f / 2.4f) - 0.055f);
}

#endif // _HESTIA_SCREEN_HLSL_
