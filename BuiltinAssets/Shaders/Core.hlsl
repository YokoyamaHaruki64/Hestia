#ifndef _HESTIA_CORE_HLSL_
#define _HESTIA_CORE_HLSL_

// すべての種類のシェーダーが使う、時刻・カメラ・サンプラーとテクスチャの取得

cbuffer PerFrameBuffer : register(b0)
{
    float time;
};

// C++ の CameraShaderConstants と並びを一致させる
cbuffer CameraBuffer : register(b1)
{
    float4x4 view;
    float4x4 proj;
    float3 cameraPos;
    uint frameIndex;                    // レイの向きを毎フレーム変えるための番号
    float4x4 viewProjection;
    float4x4 inverseViewProjection;
    float4x4 previousViewProjection;
    float3 ambientColor;                // 間接光が計算されていないところの環境色
    uint hasPreviousFrame;              // PreviousSceneColor に前フレームの画面が入っているか
    float4 backgroundColor;             // 何も描かれていない画素の色
    float2 screenSize;
    float2 cameraPadding;
};

// 画面用のテクスチャの名前の番号から、この Pass で読む画像の番号を引く表
cbuffer TextureBuffer : register(b7)
{
    uint4 textureIndices[32];
};

SamplerState WrapLinearSampler : register(s0);
SamplerState ClampLinearSampler : register(s1);
SamplerState WrapPointSampler : register(s2);
SamplerState ClampPointSampler : register(s3);
SamplerState WrapUClampVLinearSampler : register(s4);

template<typename T>
T GetResource(uint index)
{
    return ResourceDescriptorHeap[index];
}

Texture2D GetTexture2D(uint index)
{
    return GetResource<Texture2D>(index);
}

Texture2DArray<float> GetTexture2DArrayFloat(uint index)
{
    return GetResource<Texture2DArray<float> >(index);
}

float4 Sample2D(uint index, SamplerState samplerState, float2 uv)
{
    return GetTexture2D(index).Sample(samplerState, uv);
}

// 画面用のテクスチャ。番号は C++ の ViewTextureId と一致させる。Pass が Input に書いた名前だけが読め、それ以外は黒になる
#define GetScreenTextureIndex(id) textureIndices[(id) / 4][(id) % 4]
#define SceneColor GetTexture2D(GetScreenTextureIndex(0))
#define SceneDepth GetTexture2D(GetScreenTextureIndex(1))
#define PreviousSceneColor GetTexture2D(GetScreenTextureIndex(2))
#define FinalColor GetTexture2D(GetScreenTextureIndex(3))
#define GBuffer0 GetTexture2D(GetScreenTextureIndex(4))
#define GBuffer1 GetTexture2D(GetScreenTextureIndex(5))
#define GBuffer2 GetTexture2D(GetScreenTextureIndex(6))
#define GBuffer3 GetTexture2D(GetScreenTextureIndex(7))
#define MaterialMetadata GetResource<Texture2D<uint> >(GetScreenTextureIndex(8))
#define MotionVector GetTexture2D(GetScreenTextureIndex(9))

#endif // _HESTIA_CORE_HLSL_
