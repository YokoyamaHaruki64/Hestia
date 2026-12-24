/*=============================================================================

 File   : DX12Pipelines.cpp
 Desc   : Root Signature、Input Layout と PSO を管理する。

------------------------------------------------------------------------------

 Date   : 2026/11/07
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Graphics/DX12Pipelines.h"

#include "Graphics/DX12Support.h"

#include "D3DX12/d3dx12.h"

namespace Hestia
{
    void DX12Pipelines::Initialize(ID3D12Device* device)
    {
        // 全 Pass で共通の Root CBV を Frame b0、Camera b1、Light b2、Material b3 に配置する
        constexpr auto rootParamCount = static_cast<UINT>(DX12RootParameterIndex::Count);
        std::array<CD3DX12_ROOT_PARAMETER, rootParamCount> rootParams{};
        rootParams[static_cast<UINT>(DX12RootParameterIndex::PerFrameCBV)].InitAsConstantBufferView(0);
        rootParams[static_cast<UINT>(DX12RootParameterIndex::CameraCBV)].InitAsConstantBufferView(1);
        rootParams[static_cast<UINT>(DX12RootParameterIndex::LightCBV)].InitAsConstantBufferView(2);
        rootParams[static_cast<UINT>(DX12RootParameterIndex::PerMaterialCBV)].InitAsConstantBufferView(
            MATERIAL_CONSTANT_BUFFER_REGISTER);

        // UI の画像と CS の入出力の番号は b5、インスタンスの StructuredBuffer は t0 に渡す
        rootParams[static_cast<UINT>(DX12RootParameterIndex::DrawConstants)].InitAsConstants(8, 5);
        static_assert(rootParamCount == 9);
        rootParams[static_cast<UINT>(DX12RootParameterIndex::InstancesSRV)].InitAsShaderResourceView(0);

        // .litsh の Properties は b6、GBuffer が使う前フレームの World 行列は t1 に渡す
        rootParams[static_cast<UINT>(DX12RootParameterIndex::ShadingModelCBV)].InitAsConstantBufferView(
            SHADING_MODEL_CONSTANT_BUFFER_REGISTER);
        rootParams[static_cast<UINT>(DX12RootParameterIndex::PreviousWorldsSRV)].InitAsShaderResourceView(1);

        // 画面用のテクスチャの番号の表は b7 に渡す
        rootParams[static_cast<UINT>(DX12RootParameterIndex::TexturesCBV)].InitAsConstantBufferView(7);

        // Static Samplerの設定
        std::array<D3D12_STATIC_SAMPLER_DESC, 6> staticSamplers{};
        auto CreateSampler = [](D3D12_FILTER filter, D3D12_TEXTURE_ADDRESS_MODE addressMode, UINT shaderRegister)->D3D12_STATIC_SAMPLER_DESC
        {
            D3D12_STATIC_SAMPLER_DESC sampler{};
            sampler.Filter = filter;
            sampler.AddressU = addressMode;
            sampler.AddressV = addressMode;
            sampler.AddressW = addressMode;
            sampler.MipLODBias = 0.0f;
            sampler.MaxAnisotropy = 1;
            sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
            sampler.BorderColor = D3D12_STATIC_BORDER_COLOR_TRANSPARENT_BLACK;
            sampler.MinLOD = 0.0f;
            sampler.MaxLOD = D3D12_FLOAT32_MAX;
            sampler.ShaderRegister = shaderRegister;
            return sampler;
        };

        // s0〜s4 は Common.hlsl の Sampler 宣言と対応させる。s4 は U だけ Wrap し V・W を Clamp する
        staticSamplers[0] = CreateSampler(
            D3D12_FILTER_MIN_MAG_MIP_LINEAR,
            D3D12_TEXTURE_ADDRESS_MODE_WRAP, 0);
        staticSamplers[1] = CreateSampler(
            D3D12_FILTER_MIN_MAG_MIP_LINEAR,
            D3D12_TEXTURE_ADDRESS_MODE_CLAMP, 1);
        staticSamplers[2] = CreateSampler(
            D3D12_FILTER_MIN_MAG_MIP_POINT,
            D3D12_TEXTURE_ADDRESS_MODE_WRAP, 2);
        staticSamplers[3] = CreateSampler(
            D3D12_FILTER_MIN_MAG_MIP_POINT,
            D3D12_TEXTURE_ADDRESS_MODE_CLAMP, 3);
        staticSamplers[4] = CreateSampler(
            D3D12_FILTER_MIN_MAG_MIP_LINEAR,
            D3D12_TEXTURE_ADDRESS_MODE_WRAP, 4);
        staticSamplers[4].AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        staticSamplers[4].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;

        // PCF は各タップで1テクセルだけ比較し、重み付けはシェーダーで行う
        staticSamplers[5] = CreateSampler(
            D3D12_FILTER_COMPARISON_MIN_MAG_MIP_POINT,
            D3D12_TEXTURE_ADDRESS_MODE_CLAMP, 5);
        staticSamplers[5].ComparisonFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;

        // RootSignatureの作成
        D3D12_ROOT_SIGNATURE_DESC rootSignatureDesc{};
        rootSignatureDesc.NumParameters = rootParamCount;
        rootSignatureDesc.pParameters = rootParams.data();
        rootSignatureDesc.NumStaticSamplers = static_cast<UINT>(staticSamplers.size());
        rootSignatureDesc.pStaticSamplers = staticSamplers.data();
        rootSignatureDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT |
            D3D12_ROOT_SIGNATURE_FLAG_CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED;

        // 直列化の失敗は、D3D12 が返す理由の文字列を Fatal の本文に含める
        ComPtr<ID3DBlob> signatureBlob;
        ComPtr<ID3DBlob> errorBlob;
        const HRESULT serialized = D3D12SerializeRootSignature(&rootSignatureDesc, D3D_ROOT_SIGNATURE_VERSION_1,
            signatureBlob.GetAddressOf(), errorBlob.GetAddressOf());
        if (FAILED(serialized))
        {
            const std::string reason = errorBlob ? std::string(static_cast<const char*>(errorBlob->GetBufferPointer()),
                errorBlob->GetBufferSize()) : std::string{};
            CheckDX12Result(serialized, "Failed to serialize root signature. " + reason);
        }

        CheckDX12Result(device->CreateRootSignature(0, signatureBlob->GetBufferPointer(), signatureBlob->GetBufferSize(),
            IID_PPV_ARGS(m_rootSignature.GetAddressOf())), "Failed to create root signature.");

        // InputLayoutの設定
        // InputSlot は VertexStream の値と一致させ、Pass の要求 Stream で要素を抜き出せるようにする
        static constexpr D3D12_INPUT_ELEMENT_DESC inputElementDescs[] =
        {
            { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT,    0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
            { "NORMAL",   0, DXGI_FORMAT_R32G32B32_FLOAT,    1, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
            { "TANGENT",  0, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, static_cast<UINT>(offsetof(NormalTangentVertex, tangent)), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
            { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,       2, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
            { "COLOR",    0, DXGI_FORMAT_R32G32B32A32_FLOAT, 3, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        };
        m_inputLayoutDesc.NumElements = _countof(inputElementDescs);
        m_inputLayoutDesc.pInputElementDescs = inputElementDescs;
    }

    void DX12Pipelines::PrepareComputePipeline(ID3D12Device* device, std::span<const std::byte> shader, const std::string& name)
    {
        auto& pipeline = m_computePipelines[shader.data()];
        if (pipeline)
            return;

        D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
        desc.pRootSignature = m_rootSignature.Get();
        desc.CS = { shader.data(), shader.size() };
        CheckDX12Result(device->CreateComputePipelineState(&desc, IID_PPV_ARGS(pipeline.GetAddressOf())),
            "Failed to create the compute pipeline of " + name + ".");
    }

    ID3D12PipelineState* DX12Pipelines::FindComputePipeline(std::span<const std::byte> shader) const
    {
        const auto found = m_computePipelines.find(shader.data());
        return found != m_computePipelines.end() ? found->second.Get() : nullptr;
    }

    void DX12Pipelines::Finalize()
    {
        m_materialPipelines.clear();
        m_computePipelines.clear();
        m_rootSignature.Reset();
        m_inputLayoutDesc = {};
    }
}
