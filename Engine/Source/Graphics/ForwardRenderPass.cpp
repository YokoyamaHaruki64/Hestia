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
        static_assert(static_cast<unsigned int>(RenderQueue::Max) < (1u << 13));

        // ビューの背景 Material を全画面三角形で最奥に描く
        void RecordBackground(const PassExecuteContext& context, const RenderView& view)
        {
            HE_PROFILE_SCOPE("Background");

            // Texture を使わない背景 Material も描けるよう、描画の可否は Material から判断する
            if (view.clearMode != CameraClearMode::Material)
                return;

            // 同期済みの背景 Material を使う
            const auto* material = view.backgroundMaterial;
            const auto* shader = material ? material->shader : nullptr;
            if (!shader || shader->GetPasses().empty() || shader->UsesInstances())
                return;

            // 全画面三角形を記録するPassでは、メッシュ入力を要求するPipelineを使えない
            const auto& pass = shader->GetPasses().front();
            const auto& desc = pass.pipeline;
            if (pass.info.renderType != RenderType::Forward ||
                !desc.requiredVertexStreams.empty() || desc.topology != PrimitiveTopologyType::Triangle)
                return;

            auto* pipeline = context.pipelines.FindMaterialPipeline(pass);
            if (!pipeline || !context.frames.BindMaterial(*material))
                return;

            // Full-screen triangle は SV_VertexID で生成し、最遠深度で不透明物の後ろへ置く
            auto* commandList = context.frames.GetCommandList();
            commandList->SetPipelineState(pipeline);
            commandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            commandList->DrawInstanced(3, 1, 0, 0);

            HE_PROFILE_RENDER_STATS("Background", RenderStatsKind::Pass);
            HE_PROFILE_SUBMIT_RENDER((RenderCounters{ 1, 1, 1, 1, 3 }));
        }
    }


    void ForwardRenderPass::Execute(const PassExecuteContext& context, std::uint32_t viewIndex)
    {
        const auto& view = context.views[viewIndex];
        auto& work = m_views[viewIndex];

        // カメラの視錐台で可視物を集める。不透明・透明共通なので、どちらの描画件数にも重ねて提出しない
        {
            HE_PROFILE_RENDER_STATS("Forward Visibility", RenderStatsKind::Pass);
            HE_PROFILE_BREAKDOWN(RenderBreakdownCategory::Culling);
            Matrix4x4_SIMD viewProjection;
            Matrix4x4_SIMD::Multiply(view.camera.view, view.camera.projection, viewProjection);
            context.world.CollectVisible(FrustumPlanes::FromViewProjection(viewProjection), RenderType::Forward,
                work.visible);
        }

        // 並べ替えキーを書いてからバッチにまとめる
        {
            HE_PROFILE_BREAKDOWN(RenderBreakdownCategory::BuildSort);
            Build(work.visible.commands, work.visible.items);
            Sort(work);
        }

        // ビューのライト定数を接続して記録する
        HE_PROFILE_BREAKDOWN(RenderBreakdownCategory::RecordSubmit);
        context.frames.BindLight(view.lightAddress);
        HE_PROFILE_SCOPE("Forward");
        Record(work, context, view);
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

    void ForwardRenderPass::Record(const PerView& work, const PassExecuteContext& context, const RenderView& view)
    {
        // 不透明物で背景を遮り、透明物は背景を含む Color に重ねる
        const std::span<const DrawBatch> batches = work.batches;
        {
            HE_PROFILE_RENDER_STATS("Forward Opaque", RenderStatsKind::Pass);
            HE_PROFILE_SCOPE("Forward Opaque");
            HE_PROFILE_GPU_SCOPE(context.frames, "Forward Opaque", GpuBreakdownCategory::ForwardOpaque);
            RecordDrawBatches(work.visible, batches.first(work.firstTransparentBatch), context);
        }
        {
            HE_PROFILE_GPU_SCOPE(context.frames, "Background", GpuBreakdownCategory::Background);
            RecordBackground(context, view);
        }
        {
            HE_PROFILE_RENDER_STATS("Forward Transparent", RenderStatsKind::Pass);
            HE_PROFILE_SCOPE("Forward Transparent");
            HE_PROFILE_GPU_SCOPE(context.frames, "Forward Transparent", GpuBreakdownCategory::ForwardTransparent);
            RecordDrawBatches(work.visible, batches.subspan(work.firstTransparentBatch), context);
        }
    }

    void RecordDrawBatches(const VisibleSet& visible, std::span<const DrawBatch> batches,
        const PassExecuteContext& context)
    {
        auto& frames = context.frames;
        const auto& resources = context.resources;
        const std::span<const DrawCommand> commands = visible.commands;

#if HESTIA_PROFILE_COUNTERS
        RenderCounters counters;
        const bool countDraws = Profiler::IsRecordingRenderStats();
#endif

        // 指定された範囲の確定済みバッチを順番に記録
        for (const auto& batch : batches)
        {
            // バッチ共通のPSOとMaterialを設定
            const auto& draw = commands[batch.first];
            const auto& item = visible.items[draw.renderItemIndex];
            const auto& pass = *draw.shaderPass;
            auto* pipeline = context.pipelines.FindMaterialPipeline(pass);
            if (!pipeline || !frames.BindMaterial(*item.material))
                continue;

            // 全バッチを Shader 共通の Instances に接続する
            if (!frames.BindInstances(context.device, item.shader->GetInstanceLayout(),
                commands.subspan(batch.first, batch.count), visible.items, visible.worldMatrices))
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
