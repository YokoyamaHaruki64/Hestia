/*=============================================================================

 File   : DX12MaterialPipeline.cpp
 Desc   : MaterialShader の Pass に対応する DX12 Pipeline State を管理する。

------------------------------------------------------------------------------

 Date   : 2026/11/07
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Graphics/DX12Pipelines.h"
#include "Graphics/DX12Support.h"
#include "Graphics/IRenderPass.h"

#include "Asset/MaterialShader.h"
#include "D3DX12/d3dx12.h"
#include "Log/Logger.h"

namespace Hestia
{
    std::uint32_t DX12Pipelines::MakePipelineKey(const MaterialShader& shader, const MaterialShaderPass& pass)
    {
        const auto passIndex = static_cast<std::uint32_t>(&pass - shader.GetPasses().data());
        return (shader.GetHandle().index << SortKey::PASS_BITS) | passIndex;
    }

    ID3D12PipelineState* DX12Pipelines::FindMaterialPipeline(const MaterialShader& shader, const MaterialShaderPass& pass) const
    {
        const auto cached = m_materialPipelines.find(MakePipelineKey(shader, pass));
        return cached != m_materialPipelines.end() ? cached->second.Get() : nullptr;
    }

    void DX12Pipelines::PrepareMaterialPipeline(ID3D12Device* device, const MaterialShader& shader,
        const MaterialShaderPass& pass)
    {
        // Pass の RenderType から出力先が一意に決まるので PSO を Pass 単位で保持する
        const auto type = pass.info.renderType;
        const bool shadow = type == RenderType::ShadowCaster;
        if (!device || !m_rootSignature)
            return;

        // 作成に失敗して null で記録した Pass も含め、キャッシュ済みなら作り直さない
        const auto key = MakePipelineKey(shader, pass);
        if (m_materialPipelines.contains(key))
            return;

        const auto& pipeline = pass.pipeline;
        if (pipeline.vertexShader.empty() || (!shadow && pipeline.pixelShader.empty()))
            return;

        // 要求 Stream の既存レイアウトを抽出。NormalTangent の場合は同一 Slot の両要素を追加
        std::vector<D3D12_INPUT_ELEMENT_DESC> inputElements;
        inputElements.reserve(m_inputLayoutDesc.NumElements);
        for (UINT index = 0; index < m_inputLayoutDesc.NumElements; ++index)
        {
            const auto& element = m_inputLayoutDesc.pInputElementDescs[index];
            if (std::ranges::find(pipeline.requiredVertexStreams, static_cast<VertexStream>(element.InputSlot)) !=
                pipeline.requiredVertexStreams.end())
                inputElements.push_back(element);
        }

        // ShadowCaster は色を出力せず、ビュー共通の Shadow Map フォーマットへ書く
        D3D12_GRAPHICS_PIPELINE_STATE_DESC desc{};
        desc.pRootSignature = m_rootSignature.Get();
        desc.VS = { pipeline.vertexShader.data(), pipeline.vertexShader.size() };
        if (!pipeline.pixelShader.empty())
            desc.PS = { pipeline.pixelShader.data(), pipeline.pixelShader.size() };
        desc.InputLayout = { inputElements.data(), static_cast<UINT>(inputElements.size()) };

        // 色の出力先は RenderType ごとに 1 通り。並びと形式は GBufferOutput と ViewTextureCatalog に合わせる
        const auto setTargets = [&desc](std::initializer_list<DXGI_FORMAT> formats)
        {
            desc.NumRenderTargets = static_cast<UINT>(formats.size());
            std::ranges::copy(formats, desc.RTVFormats);
        };
        switch (type)
        {
        case RenderType::GBuffer:
            setTargets({ DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, DXGI_FORMAT_R16G16_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM,
                DXGI_FORMAT_R11G11B10_FLOAT, DXGI_FORMAT_R16_UINT, DXGI_FORMAT_R16G16_FLOAT });
            break;
        case RenderType::Forward:      setTargets({ DXGI_FORMAT_R16G16B16A16_FLOAT }); break;
        case RenderType::UI:           setTargets({ DXGI_FORMAT_R8G8B8A8_UNORM_SRGB }); break;
        case RenderType::ShadowCaster: break;
        }
        desc.DSVFormat = shadow ? DX12_SHADOW_DEPTH_FORMAT : DXGI_FORMAT_D24_UNORM_S8_UINT;
        desc.SampleMask = UINT_MAX;
        desc.SampleDesc.Count = 1;

        // Blend の指定を色と Alpha の合成係数へ反映
        desc.BlendState = CD3DX12_BLEND_DESC(D3D12_DEFAULT);
        auto& blend = desc.BlendState.RenderTarget[0];
        switch (pipeline.blend)
        {
        case BlendMode::None:
            break;
        case BlendMode::Alpha:
            blend.BlendEnable = TRUE;
            blend.SrcBlend = D3D12_BLEND_SRC_ALPHA;
            blend.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
            break;
        case BlendMode::Additive:
            blend.BlendEnable = TRUE;
            blend.DestBlend = D3D12_BLEND_ONE;
            blend.DestBlendAlpha = D3D12_BLEND_ONE;
            break;
        }

        // Rasterizer の描画方式、カリング面、深度クリップを設定
        desc.RasterizerState = CD3DX12_RASTERIZER_DESC(D3D12_DEFAULT);
        desc.RasterizerState.FillMode = pipeline.rasterizer.fill == FillMode::Wireframe
            ? D3D12_FILL_MODE_WIREFRAME : D3D12_FILL_MODE_SOLID;
        desc.RasterizerState.DepthClipEnable = pipeline.rasterizer.depthClip;
        switch (pipeline.rasterizer.cull)
        {
        case CullMode::None:  desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE; break;
        case CullMode::Front: desc.RasterizerState.CullMode = D3D12_CULL_MODE_FRONT; break;
        case CullMode::Back:  desc.RasterizerState.CullMode = D3D12_CULL_MODE_BACK; break;
        }

        // 光源から見た深度勾配に応じて補正し、急な面でも影が浮きすぎないよう上限を設ける
        if (shadow)
        {
            desc.RasterizerState.SlopeScaledDepthBias = 1.5f;
            desc.RasterizerState.DepthBiasClamp = 0.001f;
        }

        // ZTest が Off でも ZWrite が On なら比較を常に通して深度書き込みを維持
        const auto& depth = pipeline.depthStencil;
        desc.DepthStencilState = CD3DX12_DEPTH_STENCIL_DESC(D3D12_DEFAULT);
        desc.DepthStencilState.DepthEnable = depth.depthTest || depth.depthWrite;
        desc.DepthStencilState.DepthWriteMask = depth.depthWrite
            ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
        desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
        if (depth.depthTest)
        {
            switch (depth.depthFunc)
            {
            case CompareFunc::Less:         desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS; break;
            case CompareFunc::LessEqual:    desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL; break;
            case CompareFunc::Greater:      desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER; break;
            case CompareFunc::GreaterEqual: desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL; break;
            case CompareFunc::Equal:        desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_EQUAL; break;
            case CompareFunc::NotEqual:     desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_NOT_EQUAL; break;
            case CompareFunc::Always:       desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS; break;
            }
        }
        // IA の描画命令が使用する PrimitiveTopology の種別を設定
        switch (pipeline.topology)
        {
        case PrimitiveTopologyType::Triangle: desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE; break;
        case PrimitiveTopologyType::Line:     desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE; break;
        case PrimitiveTopologyType::Point:    desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT; break;
        }

        // 失敗も null として記録し、毎フレームの再生成とエラーログの連続出力を防ぐ
        ComPtr<ID3D12PipelineState> state;
        const HRESULT result = device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(state.GetAddressOf()));
        if (FAILED(result))
        {
            Logger::Error("Failed to create MaterialShader pipeline state for pass " + pass.info.name);
            state.Reset();
        }
        m_materialPipelines.try_emplace(key, std::move(state));
    }
}
