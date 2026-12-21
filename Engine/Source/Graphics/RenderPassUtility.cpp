/*=============================================================================

 File   : RenderPassUtility.cpp
 Desc   : 複数の描画パスが使う、範囲の並列実行・範囲カリング・並列記録をまとめる

------------------------------------------------------------------------------

 Date   : 2026/12/21
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Profiler/Profiler.h"
#include "Graphics/RenderPassUtility.h"

#include "Asset/MaterialShader.h"
#include "Graphics/DX12Descriptors.h"
#include "Graphics/DX12Frames.h"
#include "Graphics/DX12Pipelines.h"
#include "Graphics/DX12Presentation.h"
#include "Graphics/DX12Resources.h"
#include "Graphics/RenderWorld.h"
#include <algorithm>
#include <limits>
#include <utility>

namespace Hestia
{
    namespace
    {
        constexpr std::size_t CULL_OBJECTS_PER_RANGE = 4096;   // 範囲カリングで 1 範囲が受け持つ登録の最小数
        constexpr std::size_t RECORD_BATCHES_PER_RANGE = 16;   // 並列記録で 1 本のリストが受け持つバッチの最小数

        // 範囲ごとのカリング件数を合計へ加える
        void Accumulate(CullingCounters& total, const CullingCounters& counters)
        {
            total.staticCandidates += counters.staticCandidates;
            total.staticVisible += counters.staticVisible;
            total.dynamicCandidates += counters.dynamicCandidates;
            total.dynamicVisible += counters.dynamicVisible;
        }

        // 範囲ごとの描画件数を合計へ加える
        void Accumulate(RenderCounters& total, const RenderCounters& counters)
        {
            total.drawCalls += counters.drawCalls;
            total.batches += counters.batches;
            total.instances += counters.instances;
            total.triangles += counters.triangles;
            total.vertices += counters.vertices;
        }

#if HESTIA_PROFILER_ENABLED && HESTIA_PROFILE_COUNTERS
        // index の項目を開いて件数を提出し、続く深い項目を子として提出する。次に処理する添字を返す
        std::size_t SubmitStatsEntry(std::span<const PassStatsEntry> stats, std::size_t index)
        {
            const auto& entry = stats[index];
            HE_PROFILE_RENDER_STATS(entry.name, entry.kind);
            HE_PROFILE_SUBMIT_RENDER(entry.render);
            HE_PROFILE_SUBMIT_CULLING(entry.culling);

            auto next = index + 1;
            while (next < stats.size() && stats[next].depth > entry.depth)
                next = SubmitStatsEntry(stats, next);
            return next;
        }
#endif
    }

    std::uint32_t GetRangeCount(std::size_t count, std::size_t minPerRange)
    {
        // 各範囲が minPerRange 件以上になる数に、ワーカーと自分の数で上限を設ける
        const auto limit = std::min<std::size_t>(JobSystem::GetWorkerCount() + 1, MAX_PASS_RANGES - 1);
        const auto wanted = std::max<std::size_t>(1, count / minPerRange);
        return static_cast<std::uint32_t>(std::min(wanted, limit));
    }

    CullingCounters CollectVisibleRanges(const RenderWorld& world, const FrustumPlanes& frustum, RenderType type,
        VisibleSet& out, std::vector<VisibleSet>& parts, float& elapsedMs)
    {
        // 登録が少なければ分けずに直接 out へ集め、結合の手間を省く
        const auto staticCount = world.StaticCount();
        const auto dynamicCount = world.DynamicCount();
        const auto rangeCount = GetRangeCount(staticCount + dynamicCount, CULL_OBJECTS_PER_RANGE);
        if (rangeCount <= 1)
        {
            CullingCounters counters;
            elapsedMs += RunRanges(JobName("Collect Visible"), 1, [&](std::uint32_t)
            {
                counters = world.CollectVisible(frustum, type, out);
            });
            return counters;
        }

        // 範囲の大きさを SIMD のブロック（4 件）の倍数に揃え、直列の収集と同じく Static、Dynamic の順に並べる
        const auto rangeSize = ((staticCount + dynamicCount + rangeCount - 1) / rangeCount + 3) & ~std::size_t{ 3 };
        std::array<CollectRange, MAX_PASS_RANGES> ranges;
        std::uint32_t partCount = 0;
        for (std::size_t first = 0; first < staticCount; first += rangeSize)
            ranges[partCount++] = { false, first, std::min(first + rangeSize, staticCount) };
        for (std::size_t first = 0; first < dynamicCount; first += rangeSize)
            ranges[partCount++] = { true, first, std::min(first + rangeSize, dynamicCount) };

        // 範囲ごとに別の作業データへ集める。容量を残すため、要素は減らさない
        if (parts.size() < partCount)
            parts.resize(partCount);
        std::array<CullingCounters, MAX_PASS_RANGES> partCounters;
        elapsedMs += RunRanges(JobName("Collect Visible"), partCount, [&](std::uint32_t range)
        {
            partCounters[range] = world.CollectVisible(frustum, type, ranges[range], parts[range]);
        });

        // 範囲の順に結合するため、各範囲の書き込み先の位置を先に決める
        std::array<std::size_t, MAX_PASS_RANGES> matrixOffsets;
        std::array<std::size_t, MAX_PASS_RANGES> itemOffsets;
        std::array<std::size_t, MAX_PASS_RANGES> commandOffsets;
        std::size_t matrixCount = 0;
        std::size_t itemCount = 0;
        std::size_t commandCount = 0;
        CullingCounters counters;
        for (std::uint32_t range = 0; range < partCount; ++range)
        {
            const auto& part = parts[range];
            matrixOffsets[range] = std::exchange(matrixCount, matrixCount + part.worldMatrices.size());
            itemOffsets[range] = std::exchange(itemCount, itemCount + part.items.size());
            commandOffsets[range] = std::exchange(commandCount, commandCount + part.commands.size());
            Accumulate(counters, partCounters[range]);
        }

        // 前フレームの要素数を引き継ぐため、resize で構築されるのは増えた分だけになる
        out.worldMatrices.resize(matrixCount);
        out.items.resize(itemCount);
        out.commands.resize(commandCount);

        // 添字を結合後の位置へずらしながら、範囲ごとに並列に写す
        elapsedMs += RunRanges(JobName("Merge Visible"), partCount, [&](std::uint32_t range)
        {
            const auto& part = parts[range];
            std::ranges::copy(part.worldMatrices, out.worldMatrices.begin() + matrixOffsets[range]);
            for (std::size_t index = 0; index < part.items.size(); ++index)
            {
                auto item = part.items[index];
                item.objectIndex += matrixOffsets[range];
                out.items[itemOffsets[range] + index] = item;
            }
            for (std::size_t index = 0; index < part.commands.size(); ++index)
            {
                auto command = part.commands[index];
                command.renderItemIndex += itemOffsets[range];
                out.commands[commandOffsets[range] + index] = command;
            }
        });
        return counters;
    }

    void SetViewTarget(DX12CommandRecorder& recorder, const PassExecuteContext& context, const RenderView& view)
    {
        // パス間のリストで遷移とクリアを済ませた描画先へ、各リストが自分で出力先を設定する
        const auto& target = *view.targets.color;
        auto* commandList = recorder.GetCommandList();
        if (target.rtv >= 0 && !target.dsvs.empty())
        {
            const auto rtv = context.descriptors.GetRTVHandle(target.rtv);
            const auto dsv = context.descriptors.GetDSVHandle(target.dsvs[0]);
            commandList->OMSetRenderTargets(1, &rtv, FALSE, &dsv);
        }
        commandList->RSSetViewports(1, &target.viewport);
        commandList->RSSetScissorRects(1, &target.scissor);
        recorder.BindCamera(view.cameraAddress);
        recorder.BindLight(view.lightAddress);
    }

    RenderCounters RecordBatchRanges(const PassExecuteContext& context, const VisibleSet& visible,
        std::span<const DrawBatch> batches, const RecordRangeDesc& desc,
        const std::function<void(DX12CommandRecorder&)>& setup, PassOutput& output)
    {
        if (batches.empty())
            return {};

        // 範囲の大きさを先に決め、空の範囲ができないよう数を数え直す
        const std::size_t wanted = GetRangeCount(batches.size(), RECORD_BATCHES_PER_RANGE);
        const auto rangeSize = (batches.size() + wanted - 1) / wanted;
        const auto rangeCount = static_cast<std::uint32_t>((batches.size() + rangeSize - 1) / rangeSize);

        // 範囲ごとに 1 本のリストへ記録する。リストと件数は範囲の番号の位置にだけ書く
        std::array<ID3D12CommandList*, MAX_PASS_RANGES> lists{};
        std::array<RenderCounters, MAX_PASS_RANGES> counters{};
        output.times[static_cast<std::size_t>(RenderPassStage::Record)] += RunRanges(desc.jobName, rangeCount,
            [&](std::uint32_t range)
            {
                const auto first = range * rangeSize;
                auto recorder = context.frames.BeginRecord();
                setup(recorder);
                {
                    HE_PROFILE_GPU_SCOPE(recorder, desc.gpuName, desc.gpuCategory, desc.gpuParent);
                    counters[range] = RecordDrawBatches(recorder, visible,
                        batches.subspan(first, std::min(rangeSize, batches.size() - first)), context);
                }
                lists[range] = recorder.Close();
            });

        // 提出順が範囲の順になるよう、範囲の番号の順に並べる
        output.commandLists.insert(output.commandLists.end(), lists.begin(), lists.begin() + rangeCount);
        RenderCounters total;
        for (std::uint32_t range = 0; range < rangeCount; ++range)
            Accumulate(total, counters[range]);
        return total;
    }

    RenderCounters RecordDrawBatches(DX12CommandRecorder& recorder, const VisibleSet& visible,
        std::span<const DrawBatch> batches, const PassExecuteContext& context)
    {
        const std::span<const DrawCommand> commands = visible.commands;
        auto* commandList = recorder.GetCommandList();
        RenderCounters counters;

        // 指定された範囲の確定済みバッチを順番に記録
        for (const auto& batch : batches)
        {
            // バッチ共通のPSOとMaterialを設定
            const auto& draw = commands[batch.first];
            const auto& item = visible.items[draw.renderItemIndex];
            const auto& pass = *draw.shaderPass;
            auto* pipeline = context.pipelines.FindMaterialPipeline(pass);
            if (!pipeline || !recorder.BindMaterial(*item.material))
                continue;

            // 全バッチを Shader 共通の Instances に接続する
            if (!recorder.BindInstances(item.shader->GetInstanceLayout(),
                commands.subspan(batch.first, batch.count), visible.items, visible.worldMatrices))
                continue;
            commandList->SetPipelineState(pipeline);

            // Pass のトポロジと Stream で SubMesh の範囲を描画する
            const auto& subMesh = item.mesh->subMeshes[item.subMeshIndex];
            recorder.DrawMesh(context.resources, *item.mesh, subMesh, pass.pipeline.topology,
                pass.pipeline.requiredVertexStreams, static_cast<UINT>(batch.count));
#if HESTIA_PROFILE_COUNTERS
            if (context.countStats)
                counters.AddIndexedDraw(item.mesh->subMeshUniqueVertexCounts[item.subMeshIndex],
                    subMesh.indexCount, pass.pipeline.topology == PrimitiveTopologyType::Triangle,
                    static_cast<std::uint32_t>(batch.count));
#endif
        }
        return counters;
    }

    void SortCommandsByKey(std::vector<DrawCommand>& commands, std::vector<DrawCommand>& scratch)
    {
        constexpr unsigned int DIGIT_BITS = 8;
        constexpr std::size_t DIGIT_COUNT = sizeof(SortKey) * 8 / DIGIT_BITS;
        constexpr std::size_t BUCKET_COUNT = std::size_t{1} << DIGIT_BITS;
        constexpr SortKey DIGIT_MASK = BUCKET_COUNT - 1;
        const auto count = commands.size();
        if (count < 2)
            return;
        assert(count <= std::numeric_limits<std::uint32_t>::max());

        // 全桁の値の数を 1 回の走査で数える
        std::array<std::array<std::uint32_t, BUCKET_COUNT>, DIGIT_COUNT> histograms{};
        for (const auto& command : commands)
        {
            for (std::size_t digit = 0; digit < DIGIT_COUNT; ++digit)
                ++histograms[digit][(command.sortKey >> (digit * DIGIT_BITS)) & DIGIT_MASK];
        }

        // 下位の桁から振り分ける。振り分けは同じ値の中の並びを保つので、上位の桁の振り分けが下位の桁の順を崩さない
        scratch.resize(count);
        for (std::size_t digit = 0; digit < DIGIT_COUNT; ++digit)
        {
            // 全件が同じ値の桁は並びが変わらないので飛ばす
            const auto shift = static_cast<unsigned int>(digit * DIGIT_BITS);
            auto& histogram = histograms[digit];
            if (histogram[(commands.front().sortKey >> shift) & DIGIT_MASK] == count)
                continue;

            // 値ごとの書き込み開始位置に置き換えてから、元の並びの順に書き込む
            std::uint32_t offset = 0;
            for (auto& bucket : histogram)
                bucket = std::exchange(offset, offset + bucket);
            for (const auto& command : commands)
                scratch[histogram[(command.sortKey >> shift) & DIGIT_MASK]++] = command;

            // 次の桁は振り分けた結果から読む。最後に結果のある方が commands になる
            commands.swap(scratch);
        }
    }

    void SubmitPassStats([[maybe_unused]] std::span<const PassStatsEntry> stats)
    {
#if HESTIA_PROFILER_ENABLED && HESTIA_PROFILE_COUNTERS
        for (std::size_t index = 0; index < stats.size();)
            index = SubmitStatsEntry(stats, index);
#endif
    }
}
