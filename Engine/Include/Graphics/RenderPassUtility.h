/*=============================================================================

 File   : RenderPassUtility.h
 Desc   : 複数の描画パスが使う、範囲の並列実行・範囲カリング・並列記録をまとめる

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
    struct FrustumPlanes;
    enum class RenderType;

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

    /// @brief count 件を、1 範囲あたり minPerRange 件以上になるよう分ける数を返す
    /// @return 1 以上、ワーカー数 + 1 以下、MAX_PASS_RANGES - 1 以下
    /// @pre JobSystem が初期化済み
    std::uint32_t GetRangeCount(std::size_t count, std::size_t minPerRange);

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

    /// @brief [0, count) を 1 範囲あたり minPerRange 件以上の連続範囲に分け、func(first, last) を並列に実行する
    /// @return 各範囲の CPU 時間の合計（ms）
    template<class F>
    float ParallelRanges(JobName name, std::size_t count, std::size_t minPerRange, const F& func)
    {
        if (count == 0)
            return 0.0f;

        // 範囲の大きさを先に決め、空の範囲ができないよう数を数え直す
        const std::size_t wanted = GetRangeCount(count, minPerRange);
        const auto size = (count + wanted - 1) / wanted;
        const auto rangeCount = static_cast<std::uint32_t>((count + size - 1) / size);
        return RunRanges(name, rangeCount, [&func, count, size](std::uint32_t range)
        {
            const auto first = range * size;
            func(first, std::min(count, first + size));
        });
    }

    /// @brief 視錐台カリングで可視物を集める。登録が多ければ範囲ごとに並列にカリングし、範囲の順に out へ結合する
    /// @param parts 範囲ごとの作業データ。呼び出し側が持ち、容量をフレームをまたいで残す
    /// @param elapsedMs カリングと結合の CPU 時間を加える
    /// @return 判定した候補と可視の件数
    /// @note 結合後の並びは RenderWorld::CullFrustum と同じ（Static、Dynamic の順、それぞれ登録順）
    CullingCounters CullFrustumInRanges(const RenderWorld& world, const FrustumPlanes& frustum, RenderType type,
        VisibleSet& out, std::vector<VisibleSet>& parts, float& elapsedMs);

    /// @brief ビューの描画先・Viewport・Scissor・カメラ定数・ライト定数を記録器の CommandList に設定する
    void SetViewTarget(DX12CommandRecorder& recorder, const PassExecuteContext& context, const RenderView& view);

    /// @brief RecordBatchRanges の記録範囲の設定
    struct RecordRangeDesc
    {
        JobName jobName;                                // ワーカーで記録するジョブの名前
        const char* gpuName;                            // 各リストの GPU 区間の名前
        GpuBreakdownCategory gpuCategory;
        std::uint16_t gpuParent = NO_PARENT_SCOPE;      // GPU 区間の親。親はジョブの発行前に予約しておく
    };

    /// @brief バッチ列を範囲に分け、範囲ごとに記録器を借りて setup の後に記録し、範囲の順にリストを output へ足す
    /// @return 記録した描画件数。output.times の Record に CPU 時間を加える
    /// @note バッチがなければリストを作らない。setup は複数のスレッドから同時に呼ばれる
    RenderCounters RecordBatchRanges(const PassExecuteContext& context, const VisibleSet& visible,
        std::span<const DrawBatch> batches, const RecordRangeDesc& desc,
        const std::function<void(DX12CommandRecorder&)>& setup, PassOutput& output);

    /// @brief コマンド列を sortKey の昇順に基数ソートする。同じキーのコマンドは元の並びを保つ
    /// @param scratch 振り分けの作業配列。呼び出し側が持ち、容量をフレームをまたいで残す。終了後の中身は不定
    /// @note 結果のある配列を commands と交換するため、commands の要素を指すポインタやスパンは無効になる
    void SortCommandsByKey(std::vector<DrawCommand>& commands, std::vector<DrawCommand>& scratch);

    /// @brief パスの出力の統計を、深さ優先の順に現在の描画統計の項目の子として提出し直す
    /// @note レンダースレッドから呼ぶ。件数を数えない構成では何もしない
    void SubmitPassStats(std::span<const PassStatsEntry> stats);
}

#endif // _RENDER_PASS_UTILITY_H_
