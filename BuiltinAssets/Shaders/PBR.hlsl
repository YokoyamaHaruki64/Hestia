#ifndef _HESTIA_PBR_HLSL_
#define _HESTIA_PBR_HLSL_

#include "GBuffer.hlsl"

// 標準の光の計算。.litsh が書かなかった計算にはこれを使う

struct ViewData
{
    float3 worldPosition;
    float3 direction;       // 面から視点への単位ベクトル
};

struct LightData
{
    float3 direction;       // 面から光への単位ベクトル
    float3 color;           // 強さを掛けた色
    float shadow;           // 影の可視度。1 は影なし
};

float3 GetF0(SurfaceData surface)
{
    return lerp(0.04f, surface.baseColor, surface.metallic);
}

float3 EvaluateDirectPBR(SurfaceData surface, ViewData view, LightData light)
{
    const float nDotL = saturate(dot(surface.normal, light.direction));
    const float nDotV = saturate(dot(surface.normal, view.direction));
    if (nDotL <= 0.0f || nDotV <= 0.0f)
        return 0.0f;

    // GGXの法線分布、Smithの遮蔽、SchlickのFresnelで直接光を計算する
    const float roughness = clamp(surface.roughness, 0.045f, 1.0f);
    const float3 halfway = normalize(light.direction + view.direction);
    const float nDotH = saturate(dot(surface.normal, halfway));
    const float vDotH = saturate(dot(view.direction, halfway));
    const float alpha = roughness * roughness;
    const float alphaSquared = alpha * alpha;
    const float denominator = nDotH * nDotH * (alphaSquared - 1.0f) + 1.0f;
    const float distribution = alphaSquared / (3.14159265f * denominator * denominator);
    const float k = (roughness + 1.0f) * (roughness + 1.0f) * 0.125f;
    const float visibility = 0.25f / (lerp(nDotV, 1.0f, k) * lerp(nDotL, 1.0f, k));
    const float3 f0 = GetF0(surface);
    const float3 fresnel = f0 + (1.0f - f0) * pow(1.0f - vDotH, 5.0f);
    const float3 diffuse = (1.0f - fresnel) * (1.0f - surface.metallic) * surface.baseColor / 3.14159265f;
    const float3 specular = distribution * visibility * fresnel;
    return (diffuse + specular) * light.color * (nDotL * light.shadow);
}

float3 EvaluateIndirectDiffusePBR(SurfaceData surface, ViewData view, float3 irradiance)
{
    return surface.baseColor * (1.0f - surface.metallic) * irradiance * surface.occlusion;
}

float3 EvaluateIndirectSpecularPBR(SurfaceData surface, ViewData view, float3 radiance)
{
    // 反射率を Roughness と視線の角度から求める近似式（Karis）で、一様な環境光への反射を計算する
    const float nDotV = saturate(dot(surface.normal, view.direction));
    const float4 r = surface.roughness * float4(-1.0f, -0.0275f, -0.572f, 0.022f) + float4(1.0f, 0.0425f, 1.04f, -0.04f);
    const float a = min(r.x * r.x, exp2(-9.28f * nDotV)) * r.x + r.y;
    const float2 scaleBias = float2(-1.04f, 1.04f) * a + r.zw;
    return radiance * (GetF0(surface) * scaleBias.x + scaleBias.y) * surface.occlusion;
}

#endif // _HESTIA_PBR_HLSL_
