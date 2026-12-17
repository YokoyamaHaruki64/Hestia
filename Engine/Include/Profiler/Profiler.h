/*=============================================================================

 File   : Profiler.h
 Desc   : スレッド別計測と確定履歴への参照を提供する

------------------------------------------------------------------------------

 Date   : 2026/12/17
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _PROFILER_H_
#define _PROFILER_H_

#include <functional>
#include <mutex>
#include <string_view>

#include "Profiler/ProfilerConfig.h"
#include "Profiler/ProfilerTypes.h"

namespace Hestia
{
    /// @brief Engineが単一所有するCPU計測と描画統計
    class Profiler
    {
    public:
#if HESTIA_PROFILER_ENABLED
        /// @brief Render Thread起動前に計測基盤を生成する
        static void Initialize();
        /// @brief Render Thread停止後に計測基盤と登録名を破棄する
        static void Shutdown();
        /// @brief 履歴を破棄する。フレームIDはResetをまたいで増加させる
        static void Reset();
        /// @brief Main ThreadでフレームIDを予約して計測する。0は無計測
        static void BeginMainFrame(std::uint64_t frameId);
        /// @brief Main Threadの計測結果を提出する
        static void EndMainFrame();
        /// @brief 次のAppフレームで得られた前フレームの開始間隔を反映する
        static void SetFrameInterval(std::uint64_t frameId, float seconds);
        /// @brief 対応するフレームの描画計測を開始する。0は無計測
        static void BeginRenderFrame(std::uint64_t frameId);
        /// @brief Render Threadの計測結果を提出する
        static void EndRenderFrame();
        /// @brief Game DLLの解放後もShutdownまで参照できる名前を登録する
        static const char* RegisterScopeName(std::string_view name);

        /// @brief 履歴への書き込みを止めて直接参照する
        /// @note Findの戻り値はReadHistoryの生存中のみ有効
        class ReadHistory
        {
        public:
            ReadHistory();
            const FrameRecord* Find(std::uint64_t frameId) const;

            /// @brief 片方のスレッドだけが提出済みのレコードを含めて履歴を走査する
            /// @param visit m_validFlagsで提出済みスレッドを判別する。参照はReadHistoryの生存中のみ有効
            void ForEachSubmittedFrame(const std::function<void(const FrameRecord&)>& visit) const;

            /// @brief 提出済みScopeの追加や破棄を検知するための世代を返す
            std::uint64_t GetScopeRevision() const;

            std::uint64_t GetOldestFrameId() const;
            std::uint64_t GetNewestFrameId() const;
            std::uint64_t GetRevision() const;
            std::uint64_t GetSession() const;

        private:
            std::unique_lock<std::mutex> m_lock;
        };

        class BreakdownScope;

        /// @brief ネスト可能な詳細区間を記録する
        /// @param name Shutdownまで生存する終端付き文字列
        class Scope
        {
        public:
            explicit Scope(const char* name);
            ~Scope();
            Scope(const Scope&) = delete;
            Scope& operator=(const Scope&) = delete;

        private:
            friend class BreakdownScope;
            Scope() = default;
            void Begin(const char* name, ProfileClock::time_point start, std::uint8_t section);
            void End(ProfileClock::time_point end);

            std::uint16_t m_index = NO_PARENT_SCOPE;
        };

        /// @brief 排他的なCPU区間を計測し、同じ時刻から詳細イベントも作る
        class BreakdownScope
        {
        public:
            explicit BreakdownScope(MainBreakdownCategory category);
            explicit BreakdownScope(RenderBreakdownCategory category);
            ~BreakdownScope();
            BreakdownScope(const BreakdownScope&) = delete;
            BreakdownScope& operator=(const BreakdownScope&) = delete;

        private:
            void Begin(ProfileThreadKind thread, std::uint8_t section, const char* name);

            ProfileClock::time_point m_start{};
            std::uint8_t m_section = NO_BREAKDOWN_SECTION;
            Scope m_scope;
        };

        /// @brief 描画統計項目を追加し、スコープ内の提出をこの添字に対応付ける
        class RenderStatsScope
        {
        public:
            RenderStatsScope(std::string_view name, RenderStatsKind kind);
            ~RenderStatsScope();
            RenderStatsScope(const RenderStatsScope&) = delete;
            RenderStatsScope& operator=(const RenderStatsScope&) = delete;

        private:
            std::size_t m_index = NO_RENDER_STATS;
        };

        /// @brief 現在のスレッドで描画統計を集計できる場合はtrue
        static bool IsRecordingRenderStats();

        /// @brief 現在の描画統計項目へ描画件数を加える
        static void SubmitRenderCounters(const RenderCounters& counters);
        /// @brief 現在の描画統計項目へカリング件数を加える
        static void SubmitCullingCounters(const CullingCounters& counters);
#else
        static void Initialize() {}
        static void Shutdown() {}
        static void BeginRenderFrame(std::uint64_t) {}
        static void EndRenderFrame() {}
#endif
    };
}

#endif // _PROFILER_H_
