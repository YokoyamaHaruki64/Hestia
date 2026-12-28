// .litsh の関数と標準の計算をつなぐ。コンパイラが HESTIA_DIRECT などを定義し、.litsh の本文の後に読み込む
#include "PBR.hlsl"
#include "Shadow.hlsl"

#ifndef HESTIA_DIRECT
#define HESTIA_DIRECT EvaluateDirectPBR
#endif
#ifndef HESTIA_INDIRECT_DIFFUSE
#define HESTIA_INDIRECT_DIFFUSE EvaluateIndirectDiffusePBR
#endif
#ifndef HESTIA_INDIRECT_SPECULAR
#define HESTIA_INDIRECT_SPECULAR EvaluateIndirectSpecularPBR
#endif

float3 _HestiaEvaluateLighting(SurfaceData surface, float3 worldPosition, float3 irradiance, float3 radiance)
{
    ViewData viewData;
    viewData.worldPosition = worldPosition;
    viewData.direction = normalize(cameraPos - worldPosition);

    // 光の進行方向と逆向きが、面から光への向きになる
    LightData light;
    light.direction = -normalize(lightDirection);
    light.color = lightColor * lightIntensity;
    light.shadow = SampleDirectionalShadow(worldPosition, surface.normal);
    return surface.emission + HESTIA_DIRECT(surface, viewData, light) +
        HESTIA_INDIRECT_DIFFUSE(surface, viewData, irradiance) +
        HESTIA_INDIRECT_SPECULAR(surface, viewData, radiance);
}

// Forward のピクセルシェーダーから、GBuffer と同じ光の計算を使う。間接光は環境色だけになる
float3 EvaluateForwardLighting(SurfaceData surface, float3 worldPosition)
{
    return _HestiaEvaluateLighting(surface, worldPosition, ambientColor, ambientColor);
}
