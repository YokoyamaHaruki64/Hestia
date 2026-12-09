/*=============================================================================

 File   : UIRenderPass.cpp
 Desc   : UIの描画順と共用矩形を使ってGameビューへ画像を重ねる

------------------------------------------------------------------------------

 Date   : 2026/12/07
 Author : Yokoyama Haruki

===============================================================================*/

#include "pch.h"
#include "Graphics/UIRenderPass.h"

#include <algorithm>
#include <cstring>

#include "Asset/AssetSystem.h"
#include "Graphics/DX12Frames.h"
#include "Graphics/DX12Pipelines.h"
#include "Graphics/DX12Support.h"

namespace Hestia
{
    namespace
    {
        struct QuadData
        {
            std::array<PositionVertex, 4> m_positions{{
                {{ 0.0f, 0.0f, 0.0f }}, {{ 1.0f, 0.0f, 0.0f }},
                {{ 0.0f, 1.0f, 0.0f }}, {{ 1.0f, 1.0f, 0.0f }} }};
            std::array<PrimaryTexCoordVertex, 4> m_uvs{{
                {{ 0.0f, 0.0f }}, {{ 1.0f, 0.0f }}, {{ 0.0f, 1.0f }}, {{ 1.0f, 1.0f }} }};
            std::array<NormalTangentVertex, 4> m_normals{};
            std::array<std::uint16_t, 6> m_indices{ 0, 1, 2, 2, 1, 3 };
        };

        struct ImageConstants
        {
            Matrix4x4_SIMD m_world;
            std::array<ColorVertex, 4> m_colors;
        };
    }

    bool UIRenderPass::Initialize(ID3D12Device* device)
    {
        // 小さな共用矩形を1リソースへまとめ、StreamごとのViewで参照する
        const QuadData quad;
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC buffer{};
        buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        buffer.Width = sizeof(QuadData);
        buffer.Height = 1;
        buffer.DepthOrArraySize = 1;
        buffer.MipLevels = 1;
        buffer.SampleDesc.Count = 1;
        buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (!CheckDX12Result(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer,
            D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(m_quad.GetAddressOf())),
            L"Failed to create UI quad."))
            return false;

        // 頂点とインデックスは一度だけ書き込み、フレームごとの変換は定数で渡す
        void* mapped = nullptr;
        const D3D12_RANGE noRead{};
        if (!CheckDX12Result(m_quad->Map(0, &noRead, &mapped), L"Failed to map UI quad."))
            return false;
        std::memcpy(mapped, &quad, sizeof(quad));
        m_quad->Unmap(0, nullptr);

        const auto address = m_quad->GetGPUVirtualAddress();
        m_vertexViews[static_cast<size_t>(VertexStream::Position)] = {
            address + offsetof(QuadData, m_positions), sizeof(quad.m_positions), sizeof(PositionVertex) };
        m_vertexViews[static_cast<size_t>(VertexStream::PrimaryTexCoord)] = {
            address + offsetof(QuadData, m_uvs), sizeof(quad.m_uvs), sizeof(PrimaryTexCoordVertex) };
        m_vertexViews[static_cast<size_t>(VertexStream::NormalTangent)] = {
            address + offsetof(QuadData, m_normals), sizeof(quad.m_normals), sizeof(NormalTangentVertex) };
        m_indexView = { address + offsetof(QuadData, m_indices), sizeof(quad.m_indices), DXGI_FORMAT_R16_UINT };
        return true;
    }

    void UIRenderPass::Build(std::span<DrawCommand>, std::span<const RenderItem>,
        std::span<const UIRenderItem> uiSubmissions)
    {
        // 画像ごとのMaterialを解決し、未指定の画像は共通の標準Materialへつなぐ
        for (std::size_t index = 0; index < uiSubmissions.size(); ++index)
        {
            const auto& image = uiSubmissions[index];
            if (!image.material.IsValid() && !m_defaultMaterial.IsValid())
                m_defaultMaterial = AssetSystem::Load<Material>("Materials/UI/UIStandard.material");
            const auto* material = AssetSystem::Get(image.material.IsValid() ? image.material : m_defaultMaterial);
            if (material != nullptr && material->GetShader() != nullptr)
                m_draws.push_back({ index, material, image.priority });
        }
    }

    void UIRenderPass::Sort(std::span<DrawCommand>, std::span<const RenderItem>)
    {
        // 同じPriorityでは提出順を保持し、半透明の重なりを維持する
        std::ranges::stable_sort(m_draws, {}, &ImageDraw::m_priority);
    }

    void UIRenderPass::Record(std::span<const DrawCommand>, std::span<const UIRenderItem> uiSubmissions,
        const RenderPassRecordContext& context)
    {
        if (context.m_view != DX12View::Game || m_draws.empty())
            return;

        // Forward で設定した Game の描画先へ、共用の矩形を重ねる
        auto& frames = context.m_frames;
        auto* commandList = frames.GetCommandList();
        commandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        commandList->IASetIndexBuffer(&m_indexView);
        auto views = m_vertexViews;
        Matrix4x4_SIMD lastProjection;
        D3D12_GPU_VIRTUAL_ADDRESS cameraAddress = 0;

        for (const auto& draw : m_draws)
        {
            const auto& image = uiSubmissions[draw.m_itemIndex];
            const auto& material = *draw.m_material;
            const auto& shader = *material.GetShader();

            // 同じCanvas投影が続く間はカメラ定数のUploadを再利用する
            if (cameraAddress == 0 || std::memcmp(&lastProjection, &image.projection, sizeof(lastProjection)) != 0)
            {
                const CameraConstants camera{ Matrix4x4_SIMD::Identity(), image.projection, {} };
                cameraAddress = frames.UploadDrawData(context.m_device, std::as_bytes(std::span(&camera, 1)));
                if (cameraAddress == 0)
                    continue;
                lastProjection = image.projection;
                commandList->SetGraphicsRootConstantBufferView(
                    static_cast<UINT>(DX12RootParameterIndex::CameraCBV), cameraAddress);
            }

            // 共有Materialと画像ごとのMainImageを別々のRoot Parameterへ設定する
            if (!frames.BindMaterial(context.m_device, context.m_resources, context.m_descriptors, material) ||
                !frames.BindMainImage(context.m_device, context.m_resources, context.m_descriptors, image.mainImage))
                continue;

            // 行列と頂点色は記録済みDrawが読むフレーム資源にまとめて置く
            ImageConstants constants{ image.worldMatrix, {} };
            constants.m_colors.fill(ColorVertex{{ image.color.x, image.color.y, image.color.z, image.color.w }});
            const auto address = frames.UploadDrawData(context.m_device, std::as_bytes(std::span(&constants, 1)));
            if (address == 0)
                continue;

            commandList->SetGraphicsRootConstantBufferView(
                static_cast<UINT>(DX12RootParameterIndex::PerObjectCBV), address);
            if (shader.IsInstancing())
                commandList->SetGraphicsRootShaderResourceView(
                    static_cast<UINT>(DX12RootParameterIndex::InstancesSRV), address);

            views[static_cast<size_t>(VertexStream::Color)] = {
                address + offsetof(ImageConstants, m_colors), sizeof(constants.m_colors), sizeof(ColorVertex) };
            commandList->IASetVertexBuffers(0, static_cast<UINT>(views.size()), views.data());

            // 1枚の画像に対するShader Passを完了してから次のPriorityへ進む
            for (const auto& pass : shader.GetPasses())
            {
                // 共用の矩形は三角形インデックスで構成する
                if (pass.m_pipeline.m_topology != PrimitiveTopologyType::Triangle)
                    continue;

                auto* pipeline = context.m_pipelines.GetMaterialPipeline(context.m_device, pass);
                if (pipeline == nullptr)
                    continue;

                commandList->SetPipelineState(pipeline);
                commandList->DrawIndexedInstanced(6, 1, 0, 0, 0);
            }
        }
    }

    void UIRenderPass::ClearFrame()
    {
        // ECS・Assetから借用した参照を次のフレームへ持ち越さない
        m_draws.clear();
    }
}
