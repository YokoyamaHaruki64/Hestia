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
        // カメラから見える物を集める
        HE_PROFILE_SCOPE("GBuffer");
        const auto& view = context.views[viewIndex];
        auto& draws = m_drawLists[viewIndex];
        const auto culling = BuildDrawList(context.world,
            { FrustumPlanes::FromViewProjection(view.constants.viewProjection), RenderType::GBuffer }, draws, output);

        // 範囲ごとのリストがそれぞれ描画先を設定する
        const auto setup = [&](DX12CommandRecorder& recorder) { SetViewTarget(recorder, context, view, node); };
        const auto counters = RecordBatchRanges(context, draws.visible.items, draws.visible.commands, draws.batches,
            { JobName("GBuffer"), "GBuffer", GpuBreakdownCategory::GBuffer }, setup, output);

        if (!context.countStats)
            return;
        output.stats.push_back({ "GBuffer Visibility", RenderStatsKind::Pass, 0, {}, culling });
        output.stats.push_back({ "GBuffer", RenderStatsKind::Pass, 0, counters, {} });
    }
}
