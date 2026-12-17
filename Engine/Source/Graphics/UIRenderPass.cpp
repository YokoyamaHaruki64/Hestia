/*=============================================================================

 File   : UIRenderPass.cpp
 Desc   : UI Renderer の Command を Priority 順で記録する。

------------------------------------------------------------------------------

 Date   : 2026/12/07
 Author : Yokoyama Haruki

===============================================================================*/

#include "pch.h"
#include "Profiler/Profiler.h"
#include "Graphics/UIRenderPass.h"

#include <algorithm>
#include <cstring>

#include "Asset/MaterialShader.h"
#include "Graphics/DX12Frames.h"
#include "Graphics/DX12Pipelines.h"
#include "Graphics/DX12Resources.h"
#include "Graphics/DX12Support.h"

namespace Hestia
{
    namespace
    {
        struct ImageConstants
        {
            Matrix4x4_SIMD m_world;
            std::array<ColorVertex, 4> m_colors;
        };
    }

    void UIRenderPass::Prepare(std::span<const UIDrawItem> items, const DX12Resources& resources,
        const Material* missingMaterial)
    {
        // 画像と描画資源はビュー間で共通なので、フレーム先頭で解決する
        m_draws.clear();
        for (const auto& ui : items)
        {
            const auto* mesh = resources.GetMesh(ui.m_mesh);
            const auto* material = resources.GetMaterial(ui.m_material ? ui.m_material : missingMaterial);
            if (!mesh || !material || !material->m_shader)
                continue;

            const auto image = resources.ResolveTextureIndex(ui.m_mainImage, resources.WhiteTexture());
            for (std::size_t index = 0; index < mesh->m_subMeshes.size(); ++index)
            {
                for (const auto& pass : material->m_shader->GetPasses())
                {
                    if (pass.m_info.m_renderType == RenderType::Forward)
                        m_draws.push_back({ &ui, mesh, material, &pass, index, image });
                }
            }
        }

        // 符号付きの優先度で比較し、同値なら展開順を維持する
        std::ranges::stable_sort(m_draws, {}, [](const PreparedDraw& draw) { return draw.m_ui->m_priority; });
    }

    void UIRenderPass::Record(const RenderPassRecordContext& context) const
    {
        auto& frames = context.m_frames;
        auto* commandList = frames.GetCommandList();
        Matrix4x4_SIMD lastProjection;
        D3D12_GPU_VIRTUAL_ADDRESS cameraAddress = 0;

        HE_PROFILE_RENDER_STATS("UI", RenderStatsKind::Pass);
#if HESTIA_PROFILE_COUNTERS
        RenderCounters counters;
        const bool countDraws = Profiler::IsRecordingRenderStats();
#endif

        for (const auto& item : m_draws)
        {
            const auto& ui = *item.m_ui;
            const auto& pass = *item.m_pass;

            // Canvas の投影が変わったときだけ UI 用の Camera 定数を更新する
            if (cameraAddress == 0 || std::memcmp(&lastProjection, &ui.m_projection, sizeof(lastProjection)) != 0)
            {
                const CameraShaderConstants camera{ Matrix4x4_SIMD::Identity(), ui.m_projection, {} };
                cameraAddress = frames.UploadDrawData(context.m_device, std::as_bytes(std::span(&camera, 1)));
                if (cameraAddress == 0)
                    continue;
                lastProjection = ui.m_projection;
                commandList->SetGraphicsRootConstantBufferView(
                    static_cast<UINT>(DX12RootParameterIndex::CameraCBV), cameraAddress);
            }

            // Material 定数と Draw 固有の MainImage インデックスを渡す
            if (!frames.BindMaterial(context.m_device, *item.m_material))
                continue;

            commandList->SetGraphicsRoot32BitConstant(
                static_cast<UINT>(DX12RootParameterIndex::DrawConstants), item.m_mainImageIndex, 0);

            // UI の World 行列を Instances の先頭に、頂点色を後ろに置く
            ImageConstants constants{ ui.m_worldMatrix, {} };
            constants.m_colors.fill(ColorVertex{{
                ui.m_color.x, ui.m_color.y, ui.m_color.z, ui.m_color.w
            }});
            const auto address = frames.UploadDrawData(context.m_device, std::as_bytes(std::span(&constants, 1)));
            if (address == 0)
                continue;

            commandList->SetGraphicsRootShaderResourceView(
                static_cast<UINT>(DX12RootParameterIndex::InstancesSRV), address);

            std::array<D3D12_VERTEX_BUFFER_VIEW, static_cast<std::size_t>(VertexStream::Count)> views{};
            for (const auto stream : pass.m_pipeline.m_requiredVertexStreams)
                views[static_cast<std::size_t>(stream)] = context.m_resources.GetVertexBuffer(*item.m_mesh, stream).m_view;
            views[static_cast<std::size_t>(VertexStream::Color)] = {
                address + offsetof(ImageConstants, m_colors), sizeof(constants.m_colors), sizeof(ColorVertex) };

            auto topology = D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
            if (pass.m_pipeline.m_topology == PrimitiveTopologyType::Line)
                topology = D3D_PRIMITIVE_TOPOLOGY_LINELIST;
            else if (pass.m_pipeline.m_topology == PrimitiveTopologyType::Point)
                topology = D3D_PRIMITIVE_TOPOLOGY_POINTLIST;

            const auto& subMesh = item.m_mesh->m_subMeshes[item.m_subMeshIndex];
            auto* pipeline = context.m_pipelines.GetMaterialPipeline(context.m_device, pass);
            if (pipeline == nullptr)
                continue;

            commandList->SetPipelineState(pipeline);
            commandList->IASetPrimitiveTopology(topology);
            commandList->IASetVertexBuffers(0, static_cast<UINT>(views.size()), views.data());
            commandList->IASetIndexBuffer(&item.m_mesh->m_indexView);
            commandList->DrawIndexedInstanced(
                subMesh.m_indexCount, 1, subMesh.m_firstIndex, 0, 0);
#if HESTIA_PROFILE_COUNTERS
            if (countDraws)
                counters.AddIndexedDraw(item.m_mesh->m_subMeshUniqueVertexCounts[item.m_subMeshIndex],
                    subMesh.m_indexCount, pass.m_pipeline.m_topology == PrimitiveTopologyType::Triangle, 1);
#endif
        }

        HE_PROFILE_SUBMIT_RENDER(counters);
    }
}
