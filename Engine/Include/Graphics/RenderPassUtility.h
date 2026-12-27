/*=============================================================================

 File   : RenderPassUtility.h
 Desc   : 複数の描画パスが使う、範囲の並列実行・可視物の収集・並列記録をまとめる

------------------------------------------------------------------------------

 Date   : 2026/12/21
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _RENDER_PASS_UTILITY_H_
#define _RENDER_PASS_UTILITY_H_

#include "Graphics/IRenderPass.h"
#include "Job/JobSystem.h"

#include <array>
#include <cassert>
#include <chrono>
#include <functional>
#include <numeric>

namespace Hestia
{
    struct CullView;

    inline constexpr std::uint32_t MAX_PASS_RANGES = 64;   // 1 回の分割で作る範囲の上限。範囲ごとの一時領域の大きさ

    /// @brief start からの経過時間を ms で返す。時間を計測しない構成では 0
    inline float ElapsedMs([[maybe_unused]] ProfileClock::time_point start)
    {
#if HESTIA_PROFILER_ENABLED && HESTIA_PROFILE_TIMING
        return std::chrono::duration<float, std::milli>(ProfileClock::now() - start).count();
#else
        return 0.0f;
#endif
    }

    /// @brief func(range) を range = 0 ～ rangeCount - 1 で 1 回ずつ実行し、すべての終了を待つ
    /// @return 各範囲の CPU 時間の合計（ms）。時間を計測しない構成では 0
    /// @note 0 番は呼び出したスレッドで実行し、残りは HelpWait で待つ。func は複数のスレッドから同時に呼ばれるため、
    /// 範囲ごとに別の場所へ書く
    template<class F>
    float RunRanges(JobName name, std::uint32_t rangeCount, const F& func)
    {
        assert(rangeCount <= MAX_PASS_RANGES);

        // 範囲ごとの時間は、その範囲を実行したスレッドが自分の要素にだけ書く
#if HESTIA_PROFILER_ENABLED && HESTIA_PROFILE_TIMING
        std::array<float, MAX_PASS_RANGES> times{};
        const auto run = [&func, &times](std::uint32_t range)
        {
            const auto start = ProfileClock::now();
            func(range);
            times[range] = std::chrono::duration<float, std::milli>(ProfileClock::now() - start).count();
        };
#else
        const auto run = [&func](std::uint32_t range) { func(range); };
#endif

        // 1 範囲ならジョブを作らずその場で実行する
        if (rangeCount > 1)
        {
            const auto rest = JobSystem::AddBatch(name, rangeCount - 1, [&run](std::uint32_t index) { run(index + 1); });
            run(0);
            rest.HelpWait();
        }
        else if (rangeCount == 1)
            run(0);

#if HESTIA_PROFILER_ENABLED && HESTIA_PROFILE_TIMING
        return std::accumulate(times.begin(), times.begin() + rangeCount, 0.0f);
#else
        return 0.0f;
#endif
    }

    /// @brief 視錐台に入る物を集め、描く順に並べて Draw にまとめる
    /// @return 判定した候補と可視の件数。output に Build と Sort の CPU 時間を加える
    /// @note カリングは登録が多ければ範囲に分けて並列に行う。並べ替えは直列
    CullingCounters BuildDrawList(const RenderWorld& world, const CullView& view, DrawList& out, PassOutput& output);

    /// @brief Pass が宣言した描画先と、その大きさの Viewport・Scissor、ビューの定数を記録器の CommandList に設定する
    /// @param depthSlice 深度の配列のうち描く要素
    /// @note RenderTarget は宣言の順に SV_Target の 0 番から割り当てる
    void SetViewTarget(DX12CommandRecorder& recorder, const PassExecuteContext& context, const RenderView& view,
        const GraphPass& node, std::size_t depthSlice = 0);

    /// @brief 書き込み先の全画素を計算する CS を 1 回記録する
    /// @param constants b5 に渡す値
    void RecordDispatch(ID3D12GraphicsCommandList* commandList, ID3D12PipelineState* pipeline,
        std::span<const std::uint32_t> constants, const ViewImage& target);

    /// @brief RecordBatchRanges の記録範囲の設定
    struct RecordRangeDesc
    {
        JobName jobName;                                // ワーカーで記録するジョブの名前
        const char* gpuName;                            // 各リストの GPU 区間の名前
        GpuBreakdownCategory gpuCategory;
        std::uint16_t gpuParent = NO_PARENT_SCOPE;      // GPU 区間の親。親はジョブの発行前に予約しておく
    };

    /// @brief バッチ列を範囲に分け、範囲ごとに記録器を借りて setup の後に記録し、範囲の順にリストを output へ足す
    /// @return 記録した描画件数。context.countStats が false なら空。output に Record の CPU 時間を加える
    /// @note バッチがなければリストを作らない。setup は複数のスレッドから同時に呼ばれる。
    /// PSO・Material・インスタンスのいずれかを設定できないバッチは記録しない
    RenderCounters RecordBatchRanges(const PassExecuteContext& context, std::span<const RenderItem> items,
        std::span<const DrawCommand> commands, std::span<const DrawBatch> batches, const RecordRangeDesc& desc,
        const std::function<void(DX12CommandRecorder&)>& setup, PassOutput& output);

    /// @brief パスの出力の統計を、深さ優先の順に現在の描画統計の項目の子として提出し直す
    /// @note レンダースレッドから呼ぶ。件数を数えない構成では何もしない
    void SubmitPassStats(std::span<const PassStatsEntry> stats);
}

#endif // _RENDER_PASS_UTILITY_H_
