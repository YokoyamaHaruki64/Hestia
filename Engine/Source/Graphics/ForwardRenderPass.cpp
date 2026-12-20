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
#include "Graphics/SkyRenderPass.h"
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
        static_assert(static_cast<unsigned int>(RenderQueue::Max) < (1u << 13));
    }

    void ForwardRenderPass::Build(std::span<DrawCommand> commands, std::span<const RenderItem> items)
    {
        for (std::size_t index = 0; index < commands.size(); ++index)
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

    void ForwardRenderPass::Sort(std::span<DrawCommand> commands, std::span<const RenderItem> items)
    {
        constexpr std::size_t maxInstancesPerDraw = 1024; // 連続Upload領域に収まる件数で分割
        m_batches.clear();
        m_firstTransparentBatch = 0;

        // Queue と Queue 内の優先順を一度に並べ替える
        std::ranges::sort(commands, [](const DrawCommand& left, const DrawCommand& right)
        {
            if (left.sortKey != right.sortKey)
                return left.sortKey < right.sortKey;
            if (left.renderItemIndex != right.renderItemIndex)
                return left.renderItemIndex < right.renderItemIndex;
            return std::less<>{}(left.shaderPass, right.shaderPass);
        });

        // Sky の前に描くバッチだけを数え、圧縮キーが一致しても実際の描画状態を確認する
        for (std::size_t next = 0; next < commands.size();)
        {
            const auto first = next++;
            const auto& draw = commands[first];
            const bool opaque = (draw.sortKey >> RENDER_QUEUE_SHIFT) <= static_cast<std::uint16_t>(RenderQueue::GeometryLast);
            // 透明側は提出順を保つため結合せず、1 件ずつのバッチにする
            if (opaque)
            {
                ++m_firstTransparentBatch;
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
            m_batches.push_back({ first, next - first });
        }
    }

    void ForwardRenderPass::Record(std::span<const DrawCommand> commands, const RenderPassRecordContext& context)
    {
        // 不透明物で空を遮り、透明物は空を含む Color に重ねる
        const std::span<const DrawBatch> batches = m_batches;
        {
            HE_PROFILE_RENDER_STATS("Forward Opaque", RenderStatsKind::Pass);
            HE_PROFILE_SCOPE("Forward Opaque");
            HE_PROFILE_GPU_SCOPE(context.frames, "Forward Opaque", GpuBreakdownCategory::ForwardOpaque);
            RecordDrawBatches(commands, batches.first(m_firstTransparentBatch), context);
        }
        {
            HE_PROFILE_GPU_SCOPE(context.frames, "Sky", GpuBreakdownCategory::Sky);
            SkyRenderPass::Record(context);
        }
        {
            HE_PROFILE_RENDER_STATS("Forward Transparent", RenderStatsKind::Pass);
            HE_PROFILE_SCOPE("Forward Transparent");
            HE_PROFILE_GPU_SCOPE(context.frames, "Forward Transparent", GpuBreakdownCategory::ForwardTransparent);
            RecordDrawBatches(commands, batches.subspan(m_firstTransparentBatch), context);
        }
    }

    void RecordDrawBatches(std::span<const DrawCommand> commands, std::span<const DrawBatch> batches,
        const RenderPassRecordContext& context)
    {
        auto& frames = context.frames;
        const auto& resources = context.resources;

#if HESTIA_PROFILE_COUNTERS
        RenderCounters counters;
        const bool countDraws = Profiler::IsRecordingRenderStats();
#endif

        // 指定された範囲の確定済みバッチを順番に記録
        for (const auto& batch : batches)
        {
            // バッチ共通のPSOとMaterialを設定
            const auto& draw = commands[batch.first];
            const auto& item = context.renderItems[draw.renderItemIndex];
            const auto& pass = *draw.shaderPass;
            auto* pipeline = context.pipelines.GetMaterialPipeline(context.device, pass);
            if (!pipeline || !frames.BindMaterial(context.device, *item.material))
                continue;

            // 全バッチを Shader 共通の Instances に接続する
            if (!frames.BindInstances(context.device, item.shader->GetInstanceLayout(),
                commands.subspan(batch.first, batch.count), context.renderItems, context.worldMatrices))
                continue;
            frames.GetCommandList()->SetPipelineState(pipeline);

            // Pass のトポロジと Stream で SubMesh の範囲を描画する
            const auto& subMesh = item.mesh->subMeshes[item.subMeshIndex];
            frames.DrawMesh(resources, *item.mesh, subMesh, pass.pipeline.topology,
                pass.pipeline.requiredVertexStreams, static_cast<UINT>(batch.count));
#if HESTIA_PROFILE_COUNTERS
            if (countDraws)
                counters.AddIndexedDraw(item.mesh->subMeshUniqueVertexCounts[item.subMeshIndex],
                    subMesh.indexCount, pass.pipeline.topology == PrimitiveTopologyType::Triangle,
                    static_cast<std::uint32_t>(batch.count));
#endif
        }

        HE_PROFILE_SUBMIT_RENDER(counters);
    }
}
