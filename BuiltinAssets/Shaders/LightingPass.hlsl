// GBuffer から 1 つの ShadingModel の画素を計算する CS の入口
#include "Screen.hlsl"

cbuffer DrawConstants : register(b5)
{
    uint hestiaOutput;
    uint hestiaShadingModel;
};

[numthreads(8, 8, 1)]
void HestiaLightingMain(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= uint2(screenSize)))
        return;

    // 担当しない画素はすぐに終える
    RWTexture2D<float4> output = ResourceDescriptorHeap[hestiaOutput];
    const uint metadata = MaterialMetadata[id.xy];
    const uint model = GetShadingModel(metadata);

    // 何も描かれていない画素と、後で Forward が描く画素は背景色で埋める
    if (model == 0 && hestiaShadingModel == 1)
    {
        output[id.xy] = backgroundColor;
        return;
    }

    if (model != hestiaShadingModel)
        return;

    const float2 uv = (id.xy + 0.5f) / screenSize;
    const SurfaceData surface = LoadSurface(id.xy);
    ViewData viewData;
    const float depth = SceneDepth[id.xy].x;
    viewData.worldPosition = GetWorldPosition(uv, depth);
    viewData.direction = normalize(cameraPos - viewData.worldPosition);

    // 間接光は一様な環境色とする
    output[id.xy] = float4(_HestiaEvaluateLighting(surface, viewData, ambientColor, ambientColor), 1.0f);
}
