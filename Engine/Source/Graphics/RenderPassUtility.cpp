/*=============================================================================

 File   : RenderPassUtility.cpp
 Desc   : 複数の描画パスが使う、範囲の並列実行・可視物の収集・並列記録をまとめる

------------------------------------------------------------------------------

 Date   : 2026/12/21
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Profiler/Profiler.h"
#include "Graphics/RenderPassUtility.h"

#include "Asset/MaterialShader.h"
#include "D3DX12/d3dx12.h"
#include "Graphics/DX12Descriptors.h"
#include "Graphics/DX12Frames.h"
#include "Graphics/DX12Pipelines.h"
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

        // 各範囲が minPerRange 件以上になる数に、ワーカーと自分の数で上限を設ける
        std::uint32_t GetRangeCount(std::size_t count, std::size_t minPerRange)
        {
            const auto limit = std::min<std::size_t>(JobSystem::GetWorkerCount() + 1, MAX_PASS_RANGES - 1);
            const auto wanted = std::max<std::size_t>(1, count / minPerRange);
            return static_cast<std::uint32_t>(std::min(wanted, limit));
        }

        // 視錐台カリングで可視物を集める。登録が多ければ範囲ごとに並列にカリングし、範囲の順に out へ結合する。
        // 結合後の並びは RenderWorld::CullFrustum と同じ（Static、Dynamic の順、それぞれ登録順）
        CullingCounters CullFrustumInRanges(const RenderWorld& world, const CullView& view, VisibleSet& out,
            std::vector<VisibleSet>& parts, PassOutput& output)
        {
            // 登録が少なければ分けずに直接 out へ集め、結合の手間を省く
            const auto staticCount = world.StaticCount();
            const auto dynamicCount = world.DynamicCount();
            const auto rangeCount = GetRangeCount(staticCount + dynamicCount, CULL_OBJECTS_PER_RANGE);
            if (rangeCount <= 1)
            {
                CullingCounters counters;
                output.AddTime(RenderPassStage::Build, RunRanges(JobName("Frustum Culling"), 1, [&](std::uint32_t)
                {
                    counters = world.CullFrustum(view, out);
                }));
                return counters;
            }

            // 範囲の大きさを SIMD のブロック（4 件）の倍数に揃え、直列の収集と同じく Static、Dynamic の順に並べる
            const auto rangeSize = ((staticCount + dynamicCount + rangeCount - 1) / rangeCount + 3) & ~std::size_t{ 3 };
            std::array<CullRange, MAX_PASS_RANGES> ranges;
            std::uint32_t partCount = 0;
            for (std::size_t first = 0; first < staticCount; first += rangeSize)
                ranges[partCount++] = { false, first, std::min(first + rangeSize, staticCount) };
            for (std::size_t first = 0; first < dynamicCount; first += rangeSize)
                ranges[partCount++] = { true, first, std::min(first + rangeSize, dynamicCount) };

            // 範囲ごとに別の作業データへ集める。容量を残すため、要素は減らさない
            if (parts.size() < partCount)
                parts.resize(partCount);
            std::array<CullingCounters, MAX_PASS_RANGES> partCounters;
            output.AddTime(RenderPassStage::Build, RunRanges(JobName("Frustum Culling"), partCount, [&](std::uint32_t range)
            {
                partCounters[range] = world.CullFrustum(view, ranges[range], parts[range]);
            }));

            // 範囲の順に結合するため、各範囲の書き込み先の位置を先に決める
            std::array<std::size_t, MAX_PASS_RANGES> itemOffsets;
            std::array<std::size_t, MAX_PASS_RANGES> commandOffsets;
            std::array<std::size_t, MAX_PASS_RANGES> transparentOffsets;
            std::size_t itemCount = 0;
            std::size_t commandCount = 0;
            std::size_t transparentCount = 0;
            CullingCounters counters;
            for (std::uint32_t range = 0; range < partCount; ++range)
            {
                const auto& part = parts[range];
                itemOffsets[range] = std::exchange(itemCount, itemCount + part.items.size());
                commandOffsets[range] = std::exchange(commandCount, commandCount + part.commands.size());
                transparentOffsets[range] = std::exchange(transparentCount, transparentCount + part.transparentCommands.size());
                Accumulate(counters, partCounters[range]);
            }

            // 前フレームの要素数を引き継ぐため、resize で構築されるのは増えた分だけになる
            out.items.resize(itemCount);
            out.commands.resize(commandCount);
            out.transparentCommands.resize(transparentCount);

            // 添字を結合後の位置へずらしながら、範囲ごとに並列に写す
            output.AddTime(RenderPassStage::Build, RunRanges(JobName("Merge Culling"), partCount, [&](std::uint32_t range)
            {
                const auto& part = parts[range];
                std::ranges::copy(part.items, out.items.begin() + itemOffsets[range]);
                const auto merge = [&](const std::vector<DrawCommand>& source, std::vector<DrawCommand>& target, std::size_t offset)
                {
                    for (std::size_t index = 0; index < source.size(); ++index)
                    {
                        auto command = source[index];
                        command.renderItemIndex += itemOffsets[range];
                        target[offset + index] = command;
                    }
                };
                merge(part.commands, out.commands, commandOffsets[range]);
                merge(part.transparentCommands, out.transparentCommands, transparentOffsets[range]);
            }));
            return counters;
        }

        // コマンド列を sortKey の昇順に基数ソートする。同じキーのコマンドは元の並びを保つ。scratch の終了後の中身は不定
        void SortCommandsByKey(std::vector<DrawCommand>& commands, std::vector<DrawCommand>& scratch)
        {
            constexpr unsigned int DIGIT_BITS = 8;
            constexpr std::size_t DIGITS_PER_WORD = 64 / DIGIT_BITS;
            constexpr std::size_t BUCKET_COUNT = std::size_t{1} << DIGIT_BITS;
            constexpr std::uint64_t DIGIT_MASK = BUCKET_COUNT - 1;
            const auto count = commands.size();
            if (count < 2)
                return;
            assert(count <= std::numeric_limits<std::uint32_t>::max());

            // 全件が同じ値の桁は並びが変わらないので、値の違うビットを先に集めて使う桁だけを選ぶ
            SortKey difference;
            const auto first = commands.front().sortKey;
            for (const auto& command : commands)
            {
                difference.high |= command.sortKey.high ^ first.high;
                difference.low |= command.sortKey.low ^ first.low;
            }

            // 下位の語の下位の桁から順に並べる
            struct Digit
            {
                std::uint64_t SortKey::* word;
                unsigned int shift;
            };
            std::array<Digit, DIGITS_PER_WORD * 2> digits;
            std::size_t digitCount = 0;
            for (const auto word : { &SortKey::low, &SortKey::high })
            {
                for (std::size_t digit = 0; digit < DIGITS_PER_WORD; ++digit)
                {
                    const auto shift = static_cast<unsigned int>(digit * DIGIT_BITS);
                    if ((difference.*word >> shift) & DIGIT_MASK)
                        digits[digitCount++] = { word, shift };
                }
            }

            // 使う桁の値の数を 1 回の走査で数える
            std::array<std::array<std::uint32_t, BUCKET_COUNT>, DIGITS_PER_WORD * 2> histograms;
            for (std::size_t index = 0; index < digitCount; ++index)
                histograms[index].fill(0);
            for (const auto& command : commands)
            {
                for (std::size_t index = 0; index < digitCount; ++index)
                    ++histograms[index][(command.sortKey.*digits[index].word >> digits[index].shift) & DIGIT_MASK];
            }

            // 下位の桁から振り分ける。振り分けは同じ値の中の並びを保つので、上位の桁の振り分けが下位の桁の順を崩さない
            scratch.resize(count);
            for (std::size_t index = 0; index < digitCount; ++index)
            {
                // 値ごとの書き込み開始位置に置き換えてから、元の並びの順に書き込む
                const auto [word, shift] = digits[index];
                auto& histogram = histograms[index];
                std::uint32_t offset = 0;
                for (auto& bucket : histogram)
                    bucket = std::exchange(offset, offset + bucket);
                for (const auto& command : commands)
                    scratch[histogram[(command.sortKey.*word >> shift) & DIGIT_MASK]++] = command;

                // 次の桁は振り分けた結果から読む。最後に結果のある方が commands になる
                commands.swap(scratch);
            }
        }

        // 並べ替え済みのコマンド列から、キーが同じ範囲を 1 Draw にまとめて batches を作り直す
        void BuildBatches(std::span<const DrawCommand> commands, std::span<const RenderItem> items,
            std::vector<DrawBatch>& batches)
        {
            constexpr std::size_t maxInstancesPerDraw = 1024; // 連続Upload領域に収まる件数で分割
            batches.clear();
            for (std::size_t next = 0; next < commands.size();)
            {
                // キーには番号がそのまま入っているので、同じなら描画状態も同じ
                const auto first = next++;
                const auto& draw = commands[first];
                const auto limit = std::min(maxInstancesPerDraw, DX12Frames::DRAW_DATA_PAGE_SIZE /
                    items[draw.renderItemIndex].shader->GetInstanceLayout().stride);
                while (next < commands.size() && next - first < limit && commands[next].sortKey == draw.sortKey)
                    ++next;
                batches.push_back({ first, next - first });
            }
        }

        // 確定済みバッチごとに PSO・Material・インスタンスを設定して描画を記録し、描画件数を返す
        RenderCounters RecordDrawBatches(DX12CommandRecorder& recorder, std::span<const RenderItem> items,
            std::span<const DrawCommand> commands, std::span<const DrawBatch> batches, const PassExecuteContext& context)
        {
            auto* commandList = recorder.GetCommandList();
            RenderCounters counters;

            // 指定された範囲の確定済みバッチを順番に記録
            for (const auto& batch : batches)
            {
                // バッチ共通のPSOとMaterialを設定
                const auto& draw = commands[batch.first];
                const auto& item = items[draw.renderItemIndex];
                const auto& pass = *draw.shaderPass;
                auto* pipeline = context.pipelines.FindMaterialPipeline(*item.shader, pass);
                if (!pipeline || !recorder.BindMaterial(*item.material))
                    continue;

                // 全バッチを Shader 共通の Instances に接続する
                const auto instances = commands.subspan(batch.first, batch.count);
                if (!recorder.BindInstances(item.shader->GetInstanceLayout(), instances, items))
                    continue;

                // GBuffer は前フレームの行列、Forward は取り込んだ .litsh の値を使う
                const auto model = pass.info.shadingModel;
                if (pass.info.renderType == RenderType::GBuffer)
                    recorder.BindPreviousWorlds(instances, items);
                else if (model < context.shadingModels.size() && context.shadingModels[model].address != 0)
                    commandList->SetGraphicsRootConstantBufferView(DX12RootParameterIndex::ShadingModelCBV,
                        context.shadingModels[model].address);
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
    }

    CullingCounters BuildDrawList(const RenderWorld& world, const CullView& view, DrawList& out, PassOutput& output)
    {
        // Build：視錐台で可視物を集め、並べ替えキーを付ける
        const auto culling = CullFrustumInRanges(world, view, out.visible, out.parts, output);

        // Sort：不透明と影は同じ描画状態を 1 Draw にまとめ、透明は奥から手前の順を守るため 1 件ずつにする
        const auto start = ProfileClock::now();
        auto& visible = out.visible;
        SortCommandsByKey(visible.commands, out.sortScratch);
        BuildBatches(visible.commands, visible.items, out.batches);
        SortCommandsByKey(visible.transparentCommands, out.sortScratch);
        out.transparentBatches.clear();
        for (std::size_t index = 0; index < visible.transparentCommands.size(); ++index)
            out.transparentBatches.push_back({ index, 1 });
        output.AddTime(RenderPassStage::Sort, ElapsedMs(start));
        return culling;
    }

    void SetViewTarget(DX12CommandRecorder& recorder, const PassExecuteContext& context, const RenderView& view,
        const GraphPass& node, std::size_t depthSlice)
    {
        // RenderGraph が遷移とクリアを済ませた描画先を、宣言から集める
        std::array<D3D12_CPU_DESCRIPTOR_HANDLE, D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT> rtvs;
        D3D12_CPU_DESCRIPTOR_HANDLE dsv{};
        UINT count = 0;
        for (const auto& texture : node.textures)
        {
            if (texture.access == TextureAccess::RenderTarget)
                rtvs[count++] = context.descriptors.GetRTVHandle(texture.image->rtv);
            else if (texture.access == TextureAccess::DepthWrite)
                dsv = context.descriptors.GetDSVHandle(texture.image->dsvs[depthSlice]);
        }

        // リストごとに状態が初期化されるため、各リストが自分で設定する
        const CD3DX12_VIEWPORT viewport(node.textures.back().image->resource.Get());
        const CD3DX12_RECT scissor(0, 0, static_cast<LONG>(viewport.Width), static_cast<LONG>(viewport.Height));
        auto* commandList = recorder.GetCommandList();
        commandList->OMSetRenderTargets(count, rtvs.data(), FALSE, &dsv);
        commandList->RSSetViewports(1, &viewport);
        commandList->RSSetScissorRects(1, &scissor);
        recorder.BindView(view.cameraAddress, view.lightAddress, node.textureTable);
    }

    void RecordDispatch(ID3D12GraphicsCommandList* commandList, ID3D12PipelineState* pipeline,
        std::span<const std::uint32_t> constants, const ViewImage& target)
    {
        constexpr UINT GROUP_SIZE = 8;
        const auto size = target.resource->GetDesc();
        commandList->SetPipelineState(pipeline);
        commandList->SetComputeRoot32BitConstants(DX12RootParameterIndex::DrawConstants,
            static_cast<UINT>(constants.size()), constants.data(), 0);
        commandList->Dispatch((static_cast<UINT>(size.Width) + GROUP_SIZE - 1) / GROUP_SIZE,
            (size.Height + GROUP_SIZE - 1) / GROUP_SIZE, 1);
    }

    RenderCounters RecordBatchRanges(const PassExecuteContext& context, std::span<const RenderItem> items,
        std::span<const DrawCommand> commands, std::span<const DrawBatch> batches, const RecordRangeDesc& desc,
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
        output.AddTime(RenderPassStage::Record, RunRanges(desc.jobName, rangeCount, [&](std::uint32_t range)
        {
            const auto first = range * rangeSize;
            auto recorder = context.frames.BeginRecord();
            setup(recorder);
            {
                HE_PROFILE_GPU_SCOPE(recorder, desc.gpuName, desc.gpuCategory, desc.gpuParent);
                counters[range] = RecordDrawBatches(recorder, items, commands,
                    batches.subspan(first, std::min(rangeSize, batches.size() - first)), context);
            }
            lists[range] = recorder.Close();
        }));

        // 先に記録したバリアとクリアのリストを閉じ、その後ろへ範囲の番号の順に並べる
        output.CloseRecorder();
        output.commandLists.insert(output.commandLists.end(), lists.begin(), lists.begin() + rangeCount);
        RenderCounters total;
        for (std::uint32_t range = 0; range < rangeCount; ++range)
            Accumulate(total, counters[range]);
        return total;
    }

    void SubmitPassStats([[maybe_unused]] std::span<const PassStatsEntry> stats)
    {
#if HESTIA_PROFILER_ENABLED && HESTIA_PROFILE_COUNTERS
        for (std::size_t index = 0; index < stats.size();)
            index = SubmitStatsEntry(stats, index);
#endif
    }
}
