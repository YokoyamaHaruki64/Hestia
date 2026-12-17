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

using namespace Hestia;

namespace
{
    constexpr unsigned int RENDER_QUEUE_SHIFT = 64 - 13;
    constexpr unsigned int MATERIAL_SHIFT = RENDER_QUEUE_SHIFT - 32;
    constexpr SortKey DRAW_STATE_MASK = (SortKey{1} << MATERIAL_SHIFT) - 1;
    static_assert(static_cast<unsigned int>(RenderQueue::Max) < (1u << 13));
}

void ForwardRenderPass::Build(std::span<DrawCommand> commands, std::span<const RenderItem> items)
{
    for (std::size_t index = 0; index < commands.size(); ++index)
    {
        // 上位13ビットには Queue を入れ、透明側は同じ Queue 内の提出順を保つ
        auto& command = commands[index];
        const auto& item = items[command.m_renderItemIndex];
        const auto queue = command.m_shaderPass->m_info.m_renderQueue;
        command.m_sortKey = static_cast<SortKey>(queue) << RENDER_QUEUE_SHIFT;
        if (queue > static_cast<std::uint16_t>(RenderQueue::GeometryLast))
        {
            command.m_sortKey |= index;
            continue;
        }

        // 不透明側は Material を優先し、Mesh・SubMesh・Pass の組をその下に並べる
        const auto materialIndex = item.m_material->m_sortIndex;
        const auto meshAddress = reinterpret_cast<std::uintptr_t>(item.m_mesh);
        const auto meshKey = (meshAddress >> 4) ^ (meshAddress >> 23);
        const auto passAddress = reinterpret_cast<std::uintptr_t>(command.m_shaderPass);
        const auto drawState = (meshKey * 31 + item.m_subMeshIndex) * 31 + (passAddress >> 3);
        command.m_sortKey |= (static_cast<SortKey>(materialIndex) << MATERIAL_SHIFT) | (drawState & DRAW_STATE_MASK);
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
        if (left.m_sortKey != right.m_sortKey)
            return left.m_sortKey < right.m_sortKey;
        if (left.m_renderItemIndex != right.m_renderItemIndex)
            return left.m_renderItemIndex < right.m_renderItemIndex;
        return std::less<>{}(left.m_shaderPass, right.m_shaderPass);
    });

    // Sky の前に描くバッチだけを数え、圧縮キーが一致しても実際の描画状態を確認する
    for (std::size_t next = 0; next < commands.size();)
    {
        const auto first = next++;
        const auto& draw = commands[first];
        const bool opaque = (draw.m_sortKey >> RENDER_QUEUE_SHIFT) <= static_cast<std::uint16_t>(RenderQueue::GeometryLast);
        if (opaque)
        {
            ++m_firstTransparentBatch;
            const auto& item = items[draw.m_renderItemIndex];
            const auto batchLimit = std::min(maxInstancesPerDraw,
                DX12Frames::DRAW_DATA_PAGE_SIZE / item.m_shader->GetInstanceLayout().m_stride);
            while (next < commands.size() && next - first < batchLimit)
            {
                const auto& candidate = commands[next];
                const auto& nextItem = items[candidate.m_renderItemIndex];
                if (candidate.m_sortKey != draw.m_sortKey || candidate.m_shaderPass != draw.m_shaderPass ||
                    nextItem.m_material != item.m_material ||
                    nextItem.m_mesh != item.m_mesh || nextItem.m_subMeshIndex != item.m_subMeshIndex)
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
        HE_PROFILE_GPU_SCOPE(context.m_frames, "Forward Opaque", GpuBreakdownCategory::ForwardOpaque);
        RecordBatches(commands, batches.first(m_firstTransparentBatch), context);
    }
    {
        HE_PROFILE_GPU_SCOPE(context.m_frames, "Sky", GpuBreakdownCategory::Sky);
        SkyRenderPass::Record(context);
    }
    {
        HE_PROFILE_RENDER_STATS("Forward Transparent", RenderStatsKind::Pass);
        HE_PROFILE_SCOPE("Forward Transparent");
        HE_PROFILE_GPU_SCOPE(context.m_frames, "Forward Transparent", GpuBreakdownCategory::ForwardTransparent);
        RecordBatches(commands, batches.subspan(m_firstTransparentBatch), context);
    }
}

void ForwardRenderPass::RecordBatches(std::span<const DrawCommand> commands, std::span<const DrawBatch> batches,
    const RenderPassRecordContext& context)
{
    auto& frames = context.m_frames;
    const auto& resources = context.m_resources;

#if HESTIA_PROFILE_COUNTERS
    RenderCounters counters;
    const bool countDraws = Profiler::IsRecordingRenderStats();
#endif

    // 指定された範囲の確定済みバッチを順番に記録
    for (const auto& batch : batches)
    {
        // バッチ共通のPSOとMaterialを設定
        const auto& draw = commands[batch.m_first];
        const auto& item = context.m_renderItems[draw.m_renderItemIndex];
        const auto& pass = *draw.m_shaderPass;
        auto* pipeline = context.m_pipelines.GetMaterialPipeline(context.m_device, pass);
        if (!pipeline || !frames.BindMaterial(context.m_device, *item.m_material))
            continue;

        // 全バッチを Shader 共通の Instances に接続する
        if (!frames.BindInstances(context.m_device, item.m_shader->GetInstanceLayout(),
            commands.subspan(batch.m_first, batch.m_count), context.m_renderItems, context.m_worldMatrices))
            continue;
        frames.GetCommandList()->SetPipelineState(pipeline);

        // Pass のトポロジと Stream で SubMesh の範囲を描画する
        const auto& subMesh = item.m_mesh->m_subMeshes[item.m_subMeshIndex];
        frames.DrawMesh(resources, *item.m_mesh, subMesh, pass.m_pipeline.m_topology,
            pass.m_pipeline.m_requiredVertexStreams, static_cast<UINT>(batch.m_count));
#if HESTIA_PROFILE_COUNTERS
        if (countDraws)
            counters.AddIndexedDraw(item.m_mesh->m_subMeshUniqueVertexCounts[item.m_subMeshIndex],
                subMesh.m_indexCount, pass.m_pipeline.m_topology == PrimitiveTopologyType::Triangle,
                static_cast<std::uint32_t>(batch.m_count));
#endif
    }

    HE_PROFILE_SUBMIT_RENDER(counters);
}
