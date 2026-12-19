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
            Matrix4x4_SIMD world;
            std::array<ColorVertex, 4> colors;
        };
    }

    void UIRenderPass::Prepare(std::span<const UIDrawItem> items, const DX12Resources& resources,
        const Material* missingMaterial)
    {
        // 画像と描画資源はビュー間で共通なので、フレーム先頭で解決する
        m_draws.clear();
        for (const auto& ui : items)
        {
            const auto* mesh = resources.GetMesh(ui.mesh);
            const auto* material = resources.GetMaterial(ui.material ? ui.material : missingMaterial);
            if (!mesh || !material || !material->shader)
                continue;

            const auto image = resources.ResolveTextureIndex(ui.mainImage, resources.WhiteTexture());
            for (std::size_t index = 0; index < mesh->subMeshes.size(); ++index)
            {
                for (const auto& pass : material->shader->GetPasses())
                {
                    if (pass.info.renderType == RenderType::Forward)
                        m_draws.push_back({ &ui, mesh, material, &pass, index, image });
                }
            }
        }

        // 符号付きの優先度で比較し、同値なら展開順を維持する
        std::ranges::stable_sort(m_draws, {}, [](const PreparedDraw& draw) { return draw.ui->priority; });
    }

    void UIRenderPass::Record(const RenderPassRecordContext& context) const
    {
        auto& frames = context.frames;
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
            const auto& ui = *item.ui;
            const auto& pass = *item.pass;

            // Canvas の投影が変わったときだけ UI 用の Camera 定数を更新する
            if (cameraAddress == 0 || std::memcmp(&lastProjection, &ui.projection, sizeof(lastProjection)) != 0)
            {
                const CameraShaderConstants camera{ Matrix4x4_SIMD::Identity(), ui.projection, {} };
                cameraAddress = frames.UploadDrawData(context.device, std::as_bytes(std::span(&camera, 1)));
                if (cameraAddress == 0)
                    continue;
                lastProjection = ui.projection;
                commandList->SetGraphicsRootConstantBufferView(
                    static_cast<UINT>(DX12RootParameterIndex::CameraCBV), cameraAddress);
            }

            // Material 定数と Draw 固有の MainImage インデックスを渡す
            if (!frames.BindMaterial(context.device, *item.material))
                continue;

            commandList->SetGraphicsRoot32BitConstant(
                static_cast<UINT>(DX12RootParameterIndex::DrawConstants), item.mainImageIndex, 0);

            // UI の World 行列を Instances の先頭に、頂点色を後ろに置く
            ImageConstants constants{ ui.worldMatrix, {} };
            constants.colors.fill(ColorVertex{{
                ui.color.x, ui.color.y, ui.color.z, ui.color.w
            }});
            const auto address = frames.UploadDrawData(context.device, std::as_bytes(std::span(&constants, 1)));
            if (address == 0)
                continue;

            commandList->SetGraphicsRootShaderResourceView(
                static_cast<UINT>(DX12RootParameterIndex::InstancesSRV), address);

            std::array<D3D12_VERTEX_BUFFER_VIEW, static_cast<std::size_t>(VertexStream::Count)> views{};
            for (const auto stream : pass.pipeline.requiredVertexStreams)
                views[static_cast<std::size_t>(stream)] = context.resources.GetVertexBuffer(*item.mesh, stream).view;
            views[static_cast<std::size_t>(VertexStream::Color)] = {
                address + offsetof(ImageConstants, colors), sizeof(constants.colors), sizeof(ColorVertex) };

            auto topology = D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
            if (pass.pipeline.topology == PrimitiveTopologyType::Line)
                topology = D3D_PRIMITIVE_TOPOLOGY_LINELIST;
            else if (pass.pipeline.topology == PrimitiveTopologyType::Point)
                topology = D3D_PRIMITIVE_TOPOLOGY_POINTLIST;

            const auto& subMesh = item.mesh->subMeshes[item.subMeshIndex];
            auto* pipeline = context.pipelines.GetMaterialPipeline(context.device, pass);
            if (pipeline == nullptr)
                continue;

            commandList->SetPipelineState(pipeline);
            commandList->IASetPrimitiveTopology(topology);
            commandList->IASetVertexBuffers(0, static_cast<UINT>(views.size()), views.data());
            commandList->IASetIndexBuffer(&item.mesh->indexView);
            commandList->DrawIndexedInstanced(
                subMesh.indexCount, 1, subMesh.firstIndex, 0, 0);
#if HESTIA_PROFILE_COUNTERS
            if (countDraws)
                counters.AddIndexedDraw(item.mesh->subMeshUniqueVertexCounts[item.subMeshIndex],
                    subMesh.indexCount, pass.pipeline.topology == PrimitiveTopologyType::Triangle, 1);
#endif
        }

        HE_PROFILE_SUBMIT_RENDER(counters);
    }
}
