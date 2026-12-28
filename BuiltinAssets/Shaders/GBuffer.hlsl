#ifndef _HESTIA_GBUFFER_HLSL_
#define _HESTIA_GBUFFER_HLSL_

#include "Core.hlsl"

// 面の材質。GBuffer と Forward のどちらの光の計算もこの値から始める
struct SurfaceData
{
    float3 baseColor;
    float3 normal;          // ワールド空間の単位ベクトル
    float roughness;
    float metallic;
    float occlusion;        // 1 は遮蔽なし。間接光にだけ掛ける
    float3 emission;
    float2 customData;      // ShadingModel ごとに使う 0～1 の値
};

SurfaceData CreateSurfaceData()
{
    SurfaceData surface;
    surface.baseColor = 0.8f;
    surface.normal = float3(0.0f, 1.0f, 0.0f);
    surface.roughness = 0.5f;
    surface.metallic = 0.0f;
    surface.occlusion = 1.0f;
    surface.emission = 0.0f;
    surface.customData = 0.0f;
    return surface;
}

// 法線を八面体へ投影して 2 成分にする。復元と必ず組で変える
float2 EncodeNormal(float3 normal)
{
    normal /= abs(normal.x) + abs(normal.y) + abs(normal.z);
    const float2 folded = (1.0f - abs(normal.yx)) * select(normal.xy >= 0.0f, 1.0f, -1.0f);
    return (normal.z >= 0.0f ? normal.xy : folded) * 0.5f + 0.5f;
}

float3 DecodeNormal(float2 encoded)
{
    const float2 value = encoded * 2.0f - 1.0f;
    float3 normal = float3(value, 1.0f - abs(value.x) - abs(value.y));
    const float fold = saturate(-normal.z);
    normal.xy += select(normal.xy >= 0.0f, -fold, fold);
    return normalize(normal);
}

struct GBufferOutput
{
    float4 gbuffer0 : SV_Target0;
    float2 gbuffer1 : SV_Target1;
    float4 gbuffer2 : SV_Target2;
    float3 gbuffer3 : SV_Target3;
    uint metadata : SV_Target4;
    float2 motionVector : SV_Target5;
};

GBufferOutput EncodeGBuffer(SurfaceData surface, uint metadata, float2 motionVector)
{
    GBufferOutput output;
    output.gbuffer0 = float4(surface.baseColor, surface.occlusion);
    output.gbuffer1 = EncodeNormal(surface.normal);
    output.gbuffer2 = float4(surface.roughness, surface.metallic, surface.customData);
    output.gbuffer3 = surface.emission;
    output.metadata = metadata;
    output.motionVector = motionVector;
    return output;
}

SurfaceData LoadSurface(uint2 pixel)
{
    const float4 gbuffer0 = GBuffer0[pixel];
    const float4 gbuffer2 = GBuffer2[pixel];
    SurfaceData surface;
    surface.baseColor = gbuffer0.rgb;
    surface.occlusion = gbuffer0.a;
    surface.normal = DecodeNormal(GBuffer1[pixel].xy);
    surface.roughness = gbuffer2.x;
    surface.metallic = gbuffer2.y;
    surface.customData = gbuffer2.zw;
    surface.emission = GBuffer3[pixel].rgb;
    return surface;
}

uint GetShadingModel(uint metadata) { return metadata & 0xff; }
bool ReceivesSSR(uint metadata) { return (metadata & 0x100) != 0; }

// 圧縮した法線は隣の画素と混ぜると違う向きになるため、補間せずに読む
float3 SampleNormal(Texture2D normalTexture, float2 uv)
{
    return DecodeNormal(normalTexture.SampleLevel(ClampPointSampler, uv, 0).xy);
}

float4 GetClipPosition(float2 uv, float depth)
{
    return float4(uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), depth, 1.0f);
}

float2 GetScreenUV(float4 clip)
{
    return clip.xy / clip.w * float2(0.5f, -0.5f) + 0.5f;
}

float3 GetWorldPosition(float2 uv, float depth)
{
    const float4 position = mul(GetClipPosition(uv, depth), inverseViewProjection);
    return position.xyz / position.w;
}

// カメラが透視投影か。平行投影なら false
bool IsPerspective()
{
    return abs(proj[2][3]) > 0.5f;
}

// SceneDepth の値から、カメラからの奥行きを求める。透視投影と平行投影のどちらでも使える
float GetViewDepth(float depth)
{
    return IsPerspective() ? proj[3][2] / (depth - proj[2][2]) : (depth - proj[3][2]) / proj[2][2];
}

#endif // _HESTIA_GBUFFER_HLSL_
