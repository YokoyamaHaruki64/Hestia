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
        /// @pre Render Thread は停止済みで、以後は再起動しない。スレッドごとの記録先（thread_local）は
        /// 呼び出したスレッドの分しか外れないため、停止前のスレッドで Shutdown と Initialize を跨いで記録しない
        static void Shutdown();
        /// @brief 履歴を破棄する。フレームIDはResetをまたいで増加させる
        static void Reset();
        /// @brief Main ThreadでフレームIDを予約して計測する。0は無計測
        static void BeginMainFrame(std::uint64_t frameId, ProfileRecordMode mode = ProfileRecordMode::FullHistory);
        /// @brief Main Threadの計測結果を提出する
        static void EndMainFrame();
        /// @brief 次のAppフレームで得られた前フレームの開始間隔を反映する
        static void SetFrameInterval(std::uint64_t frameId, float seconds,
            ProfileRecordMode mode = ProfileRecordMode::FullHistory);
        /// @brief 対応するフレームの描画計測を開始する。0は無計測
        static void BeginRenderFrame(std::uint64_t frameId, ProfileRecordMode mode = ProfileRecordMode::FullHistory);
        /// @brief Render Threadの計測結果を提出する
        static void EndRenderFrame();

        /// @brief 保持中のフレームにFence完了後のGPU計測を合流する
        /// @note frameIdはResetをまたいで再利用しない
        static void SubmitGpuFrame(std::uint64_t frameId, GpuFrameRecord gpu,
            ProfileRecordMode mode = ProfileRecordMode::FullHistory);

        /// @brief 最新の確定集計と指定ターゲットの描画統計を値で取得する
        /// @note GPU時間はReadback済みの直近値を含む。targetKeyは照合にだけ使い、参照先は読まない
        static std::optional<LiveStats> ReadLiveStats(std::uintptr_t targetKey = 0);

        /// @brief Render Threadがフレーム集計を提出できる状態か返す
        static bool IsRecordingRenderFrame();

        /// @brief プロセスのRAM計測値を更新する。取得不能時は0
        static void SampleProcessMemory(MemoryStats& stats);

        /// @brief 現在のRender Frameへメモリ計測値を保持する
        static void SubmitMemoryStats(const MemoryStats& stats);

        /// @brief 現在のMain Frameに未提出のECS詳細を記録できるか返す
        static bool WantsEcsStats();

        /// @brief 現在のMain Frameへ構造スナップショットを移譲する
        static void SubmitEcsStats(EcsStats stats);
        /// @brief Game DLLの解放後もShutdownまで参照できる名前を登録する
        static const char* RegisterScopeName(std::string_view name);

        /// @brief JobSystemの構成を記録する。以後に予約するフレームはワーカー数分の記録先を持つ
        /// @pre ワーカーの起動前に呼ぶ
        static void SetJobSystemInfo(const JobSystemInfo& info);

        /// @brief 呼び出しスレッドが記録中のフレームを、ジョブの帰属先として返す
        /// @return FullHistoryで記録中ならそのフレーム / それ以外はframeIdが0
        static ProfileFrameRef GetCurrentFrame();

        /// @brief 呼び出したワーカースレッドの記録先を登録する
        /// @param workerIndex FrameRecord::workersの添字
        static void BeginWorkerThread(std::uint32_t workerIndex);

        /// @brief ワーカーが溜めたジョブの記録を、帰属先のフレームへ提出する
        /// @param wait true: 履歴のロックを待つ / false: 取れなければ溜めたままにする
        /// @note ワーカースレッド以外では何もしない
        static void FlushWorker(bool wait);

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

            /// @brief SetJobSystemInfoで記録した構成を返す。未記録ならworkerCountが0
            JobSystemInfo GetJobSystemInfo() const;

            std::uint64_t GetOldestFrameId() const;
            std::uint64_t GetNewestFrameId() const;
            std::uint64_t GetRevision() const;
            std::uint64_t GetSession() const;

        private:
            std::unique_lock<std::mutex> m_lock;    // 生存中は履歴への提出を止める。Profiler未初期化なら空
        };

        class BreakdownScope;
        class JobScope;
        class JobWaitScope;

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
            friend class JobScope;
            friend class JobWaitScope;
            // BreakdownScope・JobScope・JobWaitScopeが同じ開始時刻で開くための未開始Scope
            Scope() = default;
            // 現在のScopeを親としてイベントを追加し、最内のScopeにする
            void Begin(const char* name, ProfileClock::time_point start, std::uint8_t section);
            // 終了時刻を記録し、最内のScopeを親へ戻す
            void End(ProfileClock::time_point end);

            std::uint16_t m_index = NO_PARENT_SCOPE;    // スレッドのScope配列の添字。NO_PARENT_SCOPEは未記録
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
            // 対象スレッドが記録中なら区間計測を始め、FullHistoryでは詳細Scopeも開く
            void Begin(ProfileThreadKind thread, std::uint8_t section, const char* name);

            ProfileClock::time_point m_start{};
            std::uint8_t m_section = NO_BREAKDOWN_SECTION;  // NO_BREAKDOWN_SECTIONは計測していない
            Scope m_scope;                                  // FullHistoryでだけ開く詳細区間
        };

        /// @brief ジョブ1つの実行を記録する
        /// @note ワーカーでは帰属先のフレームへ溜め、Main・Renderでは記録中のフレームに通常のScopeとして記録する
        class JobScope
        {
        public:
            /// @param name Shutdownまで生存する終端付き文字列。nullptrは"Job"
            /// @param frame 登録時にGetCurrentFrameで得た帰属先
            /// @param enqueueTime 登録時刻。キュー待機時間の起点
            /// @param stolen 他のワーカーのキューから取った
            JobScope(const char* name, ProfileFrameRef frame, ProfileClock::time_point enqueueTime, bool stolen);
            ~JobScope();
            JobScope(const JobScope&) = delete;
            JobScope& operator=(const JobScope&) = delete;

        private:
            Scope m_scope;
            ProfileClock::time_point m_start{};
            std::size_t m_firstScope = 0;   // ワーカーの記録先で、このジョブの根のScopeが入る添字
            float m_queueWaitMs = 0.0f;
            bool m_stolen = false;
            bool m_outermost = false;       // ワーカーで帰属先のフレームを開いた。入れ子のジョブはfalse
            bool m_active = false;          // falseは記録しない
        };

        /// @brief JobHandleのWait・HelpWaitの待ち時間を記録する
        class JobWaitScope
        {
        public:
            /// @param help HelpWaitならtrue
            explicit JobWaitScope(bool help);
            ~JobWaitScope();
            JobWaitScope(const JobWaitScope&) = delete;
            JobWaitScope& operator=(const JobWaitScope&) = delete;

        private:
            Scope m_scope;
            ProfileClock::time_point m_start{};
            double m_helpJobMs = 0.0;       // 開始時点の、Mainがジョブを実行した時間の累計
            bool m_active = false;          // falseは記録しない
        };

        /// @brief 描画統計項目を追加し、スコープ内の提出をこの添字に対応付ける
        class RenderStatsScope
        {
        public:
            RenderStatsScope(std::string_view name, RenderStatsKind kind, std::uintptr_t targetKey = 0);
            ~RenderStatsScope();
            RenderStatsScope(const RenderStatsScope&) = delete;
            RenderStatsScope& operator=(const RenderStatsScope&) = delete;

        private:
            std::size_t m_index = NO_RENDER_STATS;  // スレッドの描画統計配列の添字。NO_RENDER_STATSは未記録
        };

        /// @brief 現在のスレッドで描画統計を集計できる場合はtrue
        static bool IsRecordingRenderStats();

        /// @brief 現在の描画統計項目へ描画件数を加える
        static void SubmitRenderCounters(const RenderCounters& counters);
        /// @brief 現在の描画統計項目へカリング件数を加える
        static void SubmitCullingCounters(const CullingCounters& counters);

        /// @brief 記録中の Render Frame へ、描画パスの段階ごとの時間を加える
        /// @note Render Thread からだけ呼ぶ。パスのジョブは自分の出力に書き、Submit でまとめて提出する
        static void SubmitRenderPassTimes(const RenderPassTimes& times);
#else
        static void Initialize() {}
        static void Shutdown() {}
        static void BeginRenderFrame(std::uint64_t, ProfileRecordMode) {}
        static void EndRenderFrame() {}
#endif
    };
}

#endif // _PROFILER_H_
