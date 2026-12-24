/*=============================================================================

 File   : GBufferPass.cpp
 Desc   : 不透明な物の材質をGBufferへ書く描画パス

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Profiler/Profiler.h"
#include "Graphics/GBufferPass.h"

#include "Asset/MaterialShader.h"
#include "Graphics/RenderPassUtility.h"
#include "Graphics/RenderWorld.h"
#include "Graphics/ViewTextures.h"

namespace Hestia
{
    using enum TextureAccess;
    using namespace ViewTextureId;

    // 何も描かれていない画素で前のフレームの値を読まないよう、すべてクリアする
    GBufferPass::GBufferPass() : IRenderPass({ "GBuffer", { { GBuffer0, RenderTarget, true }, { GBuffer1, RenderTarget, true },
        { GBuffer2, RenderTarget, true }, { GBuffer3, RenderTarget, true }, { MaterialMetadata, RenderTarget, true },
        { MotionVector, RenderTarget, true }, { SceneDepth, DepthWrite, true } } })
    {
    }

    void GBufferPass::Execute(const PassExecuteContext& context, std::uint32_t viewIndex, const GraphPass& node,
        PassOutput& output)
    {
        HE_PROFILE_SCOPE("GBuffer");
        const auto& view = context.views[viewIndex];
        auto& work = m_views[viewIndex];
        auto& times = output.times;

        // Build：カメラの視錐台で可視物を集め、並べ替えキーを付ける
        Matrix4x4_SIMD viewProjection;
        Matrix4x4_SIMD::Multiply(view.camera.view, view.camera.projection, viewProjection);
        const CullView cullView{ FrustumPlanes::FromViewProjection(viewProjection), RenderType::GBuffer };
        const auto culling = CullFrustumInRanges(context.world, cullView, work.visible, work.parts,
            times[static_cast<std::size_t>(RenderPassStage::Build)]);

        // Sort：同じ描画状態を 1 Draw にまとめる
        const auto start = ProfileClock::now();
        SortCommandsByKey(work.visible.commands, work.sortScratch);
        BuildBatches(work.visible.commands, work.visible.items, work.batches);
        times[static_cast<std::size_t>(RenderPassStage::Sort)] += ElapsedMs(start);

        // Record：範囲ごとのリストがそれぞれ描画先を設定する
        const auto setup = [&](DX12CommandRecorder& recorder) { SetViewTarget(recorder, context, view, node); };
        const auto counters = RecordBatchRanges(context, work.visible.items, work.visible.commands, work.batches,
            { JobName("GBuffer"), "GBuffer", GpuBreakdownCategory::GBuffer }, setup, output);

        if (!context.countStats)
            return;
        output.stats.push_back({ "GBuffer Visibility", RenderStatsKind::Pass, 0, {}, culling });
        output.stats.push_back({ "GBuffer", RenderStatsKind::Pass, 0, counters, {} });
    }
}
