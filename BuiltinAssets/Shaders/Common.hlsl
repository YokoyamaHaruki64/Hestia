
struct PSInput_Default
{
    float4 position : SV_POSITION;
    float3 worldPos : POSITION;
    float2 uv       : TEXCOORD0;
    float3 normal   : NORMAL;
    float4 tangent  : TANGENT;
    float4 color    : COLOR;
};

struct PSInput_Sprite
{
    float4 position : SV_POSITION;
    float2 uv       : TEXCOORD0;
    float4 color    : COLOR;
};

cbuffer PerFrameBuffer : register(b0)
{
    float time;
    uint skyTextureIndex;
};

cbuffer CameraBuffer : register(b1)
{
    float4x4 view;
    float4x4 proj;
    float3 cameraPos;
};

#define FETCH_INSTANCE_DATA() (Instances[__hestia_instanceID])

float4x4 GetWorldMatrix()
{
    return Instances[__hestia_instanceID].worldMatrix;
}

float4 TransformLocalToWorld(float3 localPosition)
{
    return mul(float4(localPosition, 1.0f), GetWorldMatrix());
}

float3 TransformLocalNormalToWorld(float3 localNormal)
{
    const float4x4 m = GetWorldMatrix();
    const float3 axisX = m[0].xyz;
    const float3 axisY = m[1].xyz;
    const float3 axisZ = m[2].xyz;
    const float3 adjX = cross(axisY, axisZ);
    const float3x3 cofactors = float3x3(adjX, cross(axisZ, axisX), cross(axisX, axisY));
    const float orientation = dot(axisX, adjX) < 0.0f ? -1.0f : 1.0f;
    return mul(localNormal, cofactors) * orientation;
}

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

#define SkyTexture GetTexture2D(skyTextureIndex)

float4 SampleSky(float3 worldDirection)
{
    const float3 direction = normalize(worldDirection);
    const float2 uv = float2(
        0.5f + atan2(direction.x, direction.z) / 6.28318530718f,
        acos(clamp(direction.y, -1.0f, 1.0f)) / 3.14159265359f);
    return SkyTexture.Sample(WrapUClampVLinearSampler, uv);
}
