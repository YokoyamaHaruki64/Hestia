// GBuffer から 1 つの ShadingModel の画素を計算する CS の入口
#include "Screen.hlsl"

cbuffer DrawConstants : register(b5)
{
    uint hestiaOutput;
    uint hestiaShadingModel;
};

// 間接光のテクスチャ。.litsh の関数名と重ならないよう、ここだけで定義する。番号は C++ の ViewTextureId と一致させる
#define IndirectDiffuse GetTexture2D(GetScreenTextureIndex(10))
#define IndirectSpecular GetTexture2D(GetScreenTextureIndex(11))

// 半解像度の拡散光を、奥行きの近い画素を優先して拡大する。a が 0 の画素には値がないので、環境色にする
float3 SampleIndirectDiffuse(float2 uv, float viewDepth)
{
    float2 size;
    IndirectDiffuse.GetDimensions(size.x, size.y);
    const float2 position = uv * size - 0.5f;
    const float2 base = floor(position);
    const float2 blend = position - base;
    float4 sum = 0.0f;
    [unroll]
    for (uint index = 0; index < 4; ++index)
    {
        const float2 offset = float2(index & 1, index >> 1);
        const float2 weights = lerp(1.0f - blend, blend, offset);
        const float4 value = IndirectDiffuse[uint2(clamp(base + offset, 0.0f, size - 1.0f))];
        const float weight = (weights.x * weights.y + 0.001f) / (0.01f + abs(value.a - viewDepth) / viewDepth);
        sum += float4(value.a > 0.0f ? value.rgb : ambientColor, 1.0f) * weight;
    }
    return sum.rgb / sum.a;
}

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

    // 間接光は先に計算されたものを受け取り、足りない分を環境色で補う
    const float3 irradiance = SampleIndirectDiffuse(uv, GetViewDepth(depth));
    const float4 reflection = IndirectSpecular[id.xy];
    const float3 radiance = lerp(ambientColor, reflection.rgb, reflection.a);
    output[id.xy] = float4(_HestiaEvaluateLighting(surface, viewData, irradiance, radiance), 1.0f);
}
