/*=============================================================================

 File   : ForwardRenderPass.cpp
 Desc   : 描画提出から GPU の Draw を記録する。

------------------------------------------------------------------------------

 Date   : 2026/11/07
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Profiler/Profiler.h"
#include "Graphics/ForwardRenderPass.h"

#include "Graphics/DX12Frames.h"
#include "Graphics/DX12Resources.h"
#include "Graphics/DX12Pipelines.h"
#include "Graphics/DX12Support.h"
#include "Graphics/IRenderPass.h"
#include "Graphics/RenderPassUtility.h"
#include "Graphics/RenderWorld.h"
#include "Asset/MaterialShader.h"
#include <algorithm>

namespace Hestia
{
    ForwardRenderPass::ForwardRenderPass() : IRenderPass({ "Forward", {
        { ViewTextureId::ShadowMap, TextureAccess::Read },
        { ViewTextureId::SceneColor, TextureAccess::RenderTarget, true },
        { ViewTextureId::SceneDepth, TextureAccess::DepthWrite, true } } })
    {
    }

    void ForwardRenderPass::Execute(const PassExecuteContext& context, std::uint32_t viewIndex, const GraphPass& node,
        PassOutput& output)
    {
        HE_PROFILE_SCOPE("Forward");
        const auto& view = context.views[viewIndex];
        auto& work = m_views[viewIndex];
        auto& times = output.times;

        // Build：カメラの視錐台で可視物を集め、並べ替えキーを付ける。不透明・透明で共通の収集
        Matrix4x4_SIMD viewProjection;
        Matrix4x4_SIMD::Multiply(view.camera.view, view.camera.projection, viewProjection);
        const auto& cameraView = view.camera.view;
        const CullView cullView{ FrustumPlanes::FromViewProjection(viewProjection), RenderType::Forward,
            { cameraView[0][2], cameraView[1][2], cameraView[2][2], cameraView[3][2] } };
        const auto culling = CullFrustumInRanges(context.world, cullView, work.visible, work.parts,
            times[static_cast<std::size_t>(RenderPassStage::Build)]);

        // Sort：キーで並べ替えてバッチにまとめる
        {
            const auto start = ProfileClock::now();
            Sort(work);
            times[static_cast<std::size_t>(RenderPassStage::Sort)] += ElapsedMs(start);
        }

        // Record：不透明物で背景を遮り、透明物は背景を含む Color に重ねる。リストはこの順に提出する
        const auto& visible = work.visible;
        const auto setup = [&](DX12CommandRecorder& recorder) { SetViewTarget(recorder, context, view, node); };
        const auto opaque = RecordBatchRanges(context, visible.items, visible.commands, work.opaqueBatches,
            { JobName("Forward Opaque"), "Forward Opaque", GpuBreakdownCategory::ForwardOpaque }, setup, output);
        const bool background = RecordBackground(context, view, node, output);
        const auto transparent = RecordBatchRanges(context, visible.items, visible.transparentCommands, work.transparentBatches,
            { JobName("Forward Transparent"), "Forward Transparent", GpuBreakdownCategory::ForwardTransparent },
            setup, output);

        // 可視の件数は不透明・透明で共通なので、どちらの描画件数にも重ねず別の項目にする
        if (!context.countStats)
            return;
        output.stats.push_back({ "Forward Visibility", RenderStatsKind::Pass, 0, {}, culling });
        output.stats.push_back({ "Forward Opaque", RenderStatsKind::Pass, 0, opaque, {} });
        if (background)
            output.stats.push_back({ "Background", RenderStatsKind::Pass, 0, RenderCounters{ 1, 1, 1, 1, 3 }, {} });
        output.stats.push_back({ "Forward Transparent", RenderStatsKind::Pass, 0, transparent, {} });
    }

    void ForwardRenderPass::Sort(PerView& work)
    {
        // 不透明は同じ描画状態を 1 Draw にまとめる
        auto& visible = work.visible;
        SortCommandsByKey(visible.commands, work.sortScratch);
        BuildBatches(visible.commands, visible.items, work.opaqueBatches);

        // 透明は奥から手前の順を守るため結合せず、1 件ずつのバッチにする
        SortCommandsByKey(visible.transparentCommands, work.sortScratch);
        work.transparentBatches.clear();
        for (std::size_t index = 0; index < visible.transparentCommands.size(); ++index)
            work.transparentBatches.push_back({ index, 1 });
    }

    bool ForwardRenderPass::RecordBackground(const PassExecuteContext& context, const RenderView& view,
        const GraphPass& node, PassOutput& output)
    {
        // Texture を使わない背景 Material も描けるよう、描画の可否は Material から判断する
        if (view.clearMode != CameraClearMode::Material)
            return false;

        // 同期済みの背景 Material を使う
        const auto* material = view.backgroundMaterial;
        const auto* shader = material ? material->shader : nullptr;
        if (!shader || shader->GetPasses().empty() || shader->UsesInstances())
            return false;

        // 全画面三角形を記録するPassでは、メッシュ入力を要求するPipelineを使えない
        const auto& pass = shader->GetPasses().front();
        const auto& desc = pass.pipeline;
        if (pass.info.renderType != RenderType::Forward ||
            !desc.requiredVertexStreams.empty() || desc.topology != PrimitiveTopologyType::Triangle)
            return false;

        // 空のリストを作らないよう、記録できることを確かめてから借りる
        auto* pipeline = context.pipelines.FindMaterialPipeline(*shader, pass);
        if (!pipeline || context.frames.FindMaterial(*material) == 0)
            return false;

        const auto start = ProfileClock::now();
        output.CloseRecorder();
        auto recorder = context.frames.BeginRecord();
        SetViewTarget(recorder, context, view, node);
        {
            // Full-screen triangle は SV_VertexID で生成し、最遠深度で不透明物の後ろへ置く
            HE_PROFILE_GPU_SCOPE(recorder, "Background", GpuBreakdownCategory::Background);
            recorder.BindMaterial(*material);
            auto* commandList = recorder.GetCommandList();
            commandList->SetPipelineState(pipeline);
            commandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            commandList->DrawInstanced(3, 1, 0, 0);
        }
        output.commandLists.push_back(recorder.Close());
        output.times[static_cast<std::size_t>(RenderPassStage::Record)] += ElapsedMs(start);
        return true;
    }
}
