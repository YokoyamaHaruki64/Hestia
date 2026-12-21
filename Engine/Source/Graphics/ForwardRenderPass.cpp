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
#include <functional>

namespace Hestia
{
    namespace
    {
        constexpr unsigned int RENDER_QUEUE_SHIFT = 64 - 13;                    // 上位 13 ビットに RenderQueue
        constexpr unsigned int MATERIAL_SHIFT = RENDER_QUEUE_SHIFT - 32;        // 続く 32 ビットに Material の Handle の index
        constexpr SortKey DRAW_STATE_MASK = (SortKey{1} << MATERIAL_SHIFT) - 1; // 下位 19 ビットに Mesh・SubMesh・Pass の比較用の値
        constexpr std::size_t KEY_COMMANDS_PER_RANGE = 16384;                  // キーを書く範囲の最小のコマンド数
        static_assert(static_cast<unsigned int>(RenderQueue::Max) < (1u << 13));
    }

    void ForwardRenderPass::Execute(const PassExecuteContext& context, std::uint32_t viewIndex, PassOutput& output)
    {
        HE_PROFILE_SCOPE("Forward");
        const auto& view = context.views[viewIndex];
        auto& work = m_views[viewIndex];
        auto& times = output.times;

        // Build：カメラの視錐台で可視物を集め、並べ替えキーを書く。不透明・透明で共通の収集
        Matrix4x4_SIMD viewProjection;
        Matrix4x4_SIMD::Multiply(view.camera.view, view.camera.projection, viewProjection);
        auto& buildMs = times[static_cast<std::size_t>(RenderPassStage::Build)];
        const auto culling = CollectVisibleRanges(context.world, FrustumPlanes::FromViewProjection(viewProjection),
            RenderType::Forward, work.visible, work.parts, buildMs);
        buildMs += ParallelRanges(JobName("Forward Keys"), work.visible.commands.size(), KEY_COMMANDS_PER_RANGE,
            [&work](std::size_t first, std::size_t last)
            {
                Build(work.visible.commands, work.visible.items, first, last);
            });

        // Sort：キーで並べ替えてバッチにまとめる
        {
            const auto start = ProfileClock::now();
            Sort(work);
            times[static_cast<std::size_t>(RenderPassStage::Sort)] += ElapsedMs(start);
        }

        // Record：不透明物で背景を遮り、透明物は背景を含む Color に重ねる。リストはこの順に提出する
        const std::span<const DrawBatch> batches = work.batches;
        const auto setup = [&context, &view](DX12CommandRecorder& recorder) { SetViewTarget(recorder, context, view); };
        const auto opaque = RecordBatchRanges(context, work.visible, batches.first(work.firstTransparentBatch),
            { JobName("Forward Opaque"), "Forward Opaque", GpuBreakdownCategory::ForwardOpaque }, setup, output);
        const bool background = RecordBackground(context, view, output);
        const auto transparent = RecordBatchRanges(context, work.visible, batches.subspan(work.firstTransparentBatch),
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

    void ForwardRenderPass::Build(std::span<DrawCommand> commands, std::span<const RenderItem> items,
        std::size_t first, std::size_t last)
    {
        for (std::size_t index = first; index < last; ++index)
        {
            // 上位13ビットには Queue を入れ、透明側は同じ Queue 内の提出順を保つ
            auto& command = commands[index];
            const auto& item = items[command.renderItemIndex];
            const auto queue = command.shaderPass->info.renderQueue;
            command.sortKey = static_cast<SortKey>(queue) << RENDER_QUEUE_SHIFT;
            if (queue > static_cast<std::uint16_t>(RenderQueue::GeometryLast))
            {
                command.sortKey |= index;
                continue;
            }

            // 不透明側は Material を優先し、Mesh・SubMesh・Pass の組をその下に並べる
            const auto materialIndex = item.material->sortIndex;
            const auto meshAddress = reinterpret_cast<std::uintptr_t>(item.mesh);
            const auto meshKey = (meshAddress >> 4) ^ (meshAddress >> 23);
            const auto passAddress = reinterpret_cast<std::uintptr_t>(command.shaderPass);
            const auto drawState = (meshKey * 31 + item.subMeshIndex) * 31 + (passAddress >> 3);
            command.sortKey |= (static_cast<SortKey>(materialIndex) << MATERIAL_SHIFT) | (drawState & DRAW_STATE_MASK);
        }
    }

    void ForwardRenderPass::Sort(PerView& work)
    {
        constexpr std::size_t maxInstancesPerDraw = 1024; // 連続Upload領域に収まる件数で分割
        const std::span<DrawCommand> commands = work.visible.commands;
        const std::span<const RenderItem> items = work.visible.items;
        work.batches.clear();
        work.firstTransparentBatch = 0;

        // Queue と Queue 内の優先順を一度に並べ替える
        std::ranges::sort(commands, [](const DrawCommand& left, const DrawCommand& right)
        {
            if (left.sortKey != right.sortKey)
                return left.sortKey < right.sortKey;
            if (left.renderItemIndex != right.renderItemIndex)
                return left.renderItemIndex < right.renderItemIndex;
            return std::less<>{}(left.shaderPass, right.shaderPass);
        });

        // 背景の前に描くバッチだけを数え、圧縮キーが一致しても実際の描画状態を確認する
        for (std::size_t next = 0; next < commands.size();)
        {
            const auto first = next++;
            const auto& draw = commands[first];
            const bool opaque = (draw.sortKey >> RENDER_QUEUE_SHIFT) <= static_cast<std::uint16_t>(RenderQueue::GeometryLast);
            // 透明側は提出順を保つため結合せず、1 件ずつのバッチにする
            if (opaque)
            {
                ++work.firstTransparentBatch;
                const auto& item = items[draw.renderItemIndex];
                const auto batchLimit = std::min(maxInstancesPerDraw,
                    DX12Frames::DRAW_DATA_PAGE_SIZE / item.shader->GetInstanceLayout().stride);
                while (next < commands.size() && next - first < batchLimit)
                {
                    const auto& candidate = commands[next];
                    const auto& nextItem = items[candidate.renderItemIndex];
                    if (candidate.sortKey != draw.sortKey || candidate.shaderPass != draw.shaderPass ||
                        nextItem.material != item.material ||
                        nextItem.mesh != item.mesh || nextItem.subMeshIndex != item.subMeshIndex)
                        break;
                    ++next;
                }
            }
            work.batches.push_back({ first, next - first });
        }
    }

    bool ForwardRenderPass::RecordBackground(const PassExecuteContext& context, const RenderView& view,
        PassOutput& output)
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
        auto* pipeline = context.pipelines.FindMaterialPipeline(pass);
        if (!pipeline || context.frames.FindMaterial(*material) == 0)
            return false;

        const auto start = ProfileClock::now();
        auto recorder = context.frames.BeginRecord();
        SetViewTarget(recorder, context, view);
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
