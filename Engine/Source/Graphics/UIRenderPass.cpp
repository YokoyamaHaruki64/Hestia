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
#include "Graphics/RenderPassUtility.h"
#include "Graphics/ViewTextures.h"

namespace Hestia
{
    namespace
    {
        // UI 1 件分を Upload 領域へ書く形式。先頭を Instances、後ろを Color Stream として参照する
        struct ImageConstants
        {
            Matrix4x4_SIMD world;
            std::array<ColorVertex, 4> colors;          // 矩形の 4 頂点ぶん。すべて同じ色
        };
    }

    UIRenderPass::UIRenderPass() : IRenderPass({ "UI", {
        { ViewTextureId::FinalColor, TextureAccess::RenderTarget },
        { ViewTextureId::SceneDepth, TextureAccess::DepthWrite } }, GpuBreakdownCategory::Count, RenderFeature::UI })
    {
    }

    void UIRenderPass::Prepare(const PassExecuteContext& context)
    {
        // 画像と描画資源はビュー間で共通なので、フレーム先頭で解決する
        const auto& resources = context.resources;
        m_draws.clear();
        for (const auto& ui : context.uiItems)
        {
            const auto* mesh = resources.GetMesh(ui.mesh);
            const auto* material = resources.GetMaterial(ui.material ? ui.material : context.missingMaterial);
            if (!mesh || !material || !material->shader)
                continue;

            const auto image = resources.ResolveTextureIndex(ui.mainImage, resources.WhiteTexture());
            for (std::size_t index = 0; index < mesh->subMeshes.size(); ++index)
            {
                for (const auto& pass : material->shader->GetPasses())
                {
                    if (pass.info.renderType == RenderType::UI)
                        m_draws.push_back({ &ui, mesh, material, &pass, index, image });
                }
            }
        }

        // 符号付きの優先度で比較し、同値なら展開順を維持する
        std::ranges::stable_sort(m_draws, {}, [](const PreparedDraw& draw) { return draw.ui->priority; });
    }

    void UIRenderPass::Execute(const PassExecuteContext& context, std::uint32_t viewIndex, const GraphPass& node,
        PassOutput& output)
    {
        // 描くものがなくても、統計の項目はビューごとに残す
        HE_PROFILE_SCOPE("UI");
        RenderCounters counters;
        if (m_draws.empty())
        {
            if (context.countStats)
                output.stats.push_back({ "UI", RenderStatsKind::Pass, 0, counters, {} });
            return;
        }

        // ビューの描画先へ重ねる。GPU 区間はリストを閉じる前に終える
        const auto start = ProfileClock::now();
        auto& recorder = output.GetRecorder(context.frames);
        SetViewTarget(recorder, context, context.views[viewIndex], node);
        {
            HE_PROFILE_GPU_SCOPE(recorder, "UI", GpuBreakdownCategory::UI);
            counters = Record(recorder, context);
        }
        output.CloseRecorder();
        output.times[static_cast<std::size_t>(RenderPassStage::Record)] += ElapsedMs(start);
        if (context.countStats)
            output.stats.push_back({ "UI", RenderStatsKind::Pass, 0, counters, {} });
    }

    RenderCounters UIRenderPass::Record(DX12CommandRecorder& recorder, const PassExecuteContext& context) const
    {
        auto* commandList = recorder.GetCommandList();
        Matrix4x4_SIMD lastProjection;
        D3D12_GPU_VIRTUAL_ADDRESS cameraAddress = 0;
        RenderCounters counters;

        for (const auto& item : m_draws)
        {
            const auto& ui = *item.ui;
            const auto& pass = *item.pass;

            // Canvas の投影が変わったときだけ UI 用の Camera 定数を更新する
            if (cameraAddress == 0 || std::memcmp(&lastProjection, &ui.projection, sizeof(lastProjection)) != 0)
            {
                const CameraShaderConstants camera{ .projection = ui.projection, .viewProjection = ui.projection };
                cameraAddress = recorder.Upload(std::as_bytes(std::span(&camera, 1)));
                if (cameraAddress == 0)
                    continue;
                lastProjection = ui.projection;
                recorder.BindCamera(cameraAddress);
            }

            // Material 定数と Draw 固有の MainImage インデックスを渡す
            if (!recorder.BindMaterial(*item.material))
                continue;

            commandList->SetGraphicsRoot32BitConstant(
                static_cast<UINT>(DX12RootParameterIndex::DrawConstants), item.mainImageIndex, 0);

            // UI の World 行列を Instances の先頭に、頂点色を後ろに置く
            ImageConstants constants{ ui.worldMatrix, {} };
            constants.colors.fill(ColorVertex{{
                ui.color.r, ui.color.g, ui.color.b, ui.color.a
            }});
            const auto address = recorder.Upload(std::as_bytes(std::span(&constants, 1)));
            if (address == 0)
                continue;

            commandList->SetGraphicsRootShaderResourceView(
                static_cast<UINT>(DX12RootParameterIndex::InstancesSRV), address);

            // Pass が要求する Stream を接続し、Color だけは UI の色を書いた領域へ差し替える
            std::array<D3D12_VERTEX_BUFFER_VIEW, static_cast<std::size_t>(VertexStream::Count)> views{};
            for (const auto stream : pass.pipeline.requiredVertexStreams)
                views[static_cast<std::size_t>(stream)] = context.resources.GetVertexBuffer(*item.mesh, stream).view;
            views[static_cast<std::size_t>(VertexStream::Color)] = {
                address + offsetof(ImageConstants, colors), sizeof(constants.colors), sizeof(ColorVertex) };

            // SubMesh の範囲を 1 インスタンスで描画する
            const auto& subMesh = item.mesh->subMeshes[item.subMeshIndex];
            auto* pipeline = context.pipelines.FindMaterialPipeline(*item.material->shader, pass);
            if (pipeline == nullptr)
                continue;

            commandList->SetPipelineState(pipeline);
            commandList->IASetPrimitiveTopology(DX12Frames::ToPrimitiveTopology(pass.pipeline.topology));
            commandList->IASetVertexBuffers(0, static_cast<UINT>(views.size()), views.data());
            commandList->IASetIndexBuffer(&item.mesh->indexView);
            commandList->DrawIndexedInstanced(
                subMesh.indexCount, 1, subMesh.firstIndex, 0, 0);
#if HESTIA_PROFILE_COUNTERS
            if (context.countStats)
                counters.AddIndexedDraw(item.mesh->subMeshUniqueVertexCounts[item.subMeshIndex],
                    subMesh.indexCount, pass.pipeline.topology == PrimitiveTopologyType::Triangle, 1);
#endif
        }
        return counters;
    }
}
