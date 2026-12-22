/*=============================================================================

 File   : ProfilerDetailsBuilder.h
 Desc   : 選択フレームからHierarchyとTimelineの表示データを構築する

------------------------------------------------------------------------------

 Date   : 2026/12/17
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _PROFILER_DETAILS_BUILDER_H_
#define _PROFILER_DETAILS_BUILDER_H_

#include <string_view>

#include "Profiler/Profiler.h"

namespace Hestia
{
    /// @brief 選択フレームのHierarchyと、実時間で重なるScopeのTimelineを構築する
    class ProfilerDetailsBuilder
    {
    public:
        enum class SortColumn { Name, TotalMs, SelfMs, TotalPercent, SelfPercent, Calls, AvgMs, MaxMs };

        struct HierarchyNode
        {
            std::string_view name;
            double totalMs = 0.0;
            double selfMs = 0.0;
            double maxMs = 0.0;     // 1回の区間の最長
            std::uint32_t calls = 0;
            std::vector<std::size_t> children;
        };

        struct ThreadDetails
        {
            std::vector<HierarchyNode> nodes;
            std::vector<std::size_t> roots;
            double totalMs = 0.0;
        };

        struct HierarchyRoot
        {
            ProfileThreadKind thread;
            std::size_t nodeIndex;
        };

        struct TimelineItem
        {
            std::string_view name;
            double startMs;
            double endMs;
            std::uint16_t depth;
            std::uint8_t section;
            ProfileThreadKind thread;
            std::uint64_t frameId;              // 区間が属する（ワーカーでは帰属する）フレーム
            std::uint32_t worker = 0;           // Workerの区間だけが使うワーカーの添字
            float queueWaitMs = 0.0f;           // hasJobInfoのときだけ有効
            bool stolen = false;                // hasJobInfoのときだけ有効
            bool hasJobInfo = false;            // ワーカーで実行したジョブの根の区間
        };

        /// @brief 選択フレーム内の同じ親・同じ名前の区間を集約する
        /// @note ScopeEventの名前はProfilerが所有する
        void BuildHierarchy(const FrameRecord& frame);

        /// @brief 選択フレームのGPU階層と相対時刻のTimelineを構築する
        void BuildGpuDetails(const FrameRecord& frame);

        /// @brief 選択フレームの原点と履歴全体の移動可能範囲を更新する
        void PrepareTimeline(const FrameRecord& selectedFrame, const Profiler::ReadHistory& history);

        /// @brief 共通原点からの相対時刻で、表示範囲に重なるScopeを取り直す
        void UpdateTimelineView(double startMs, double endMs, const Profiler::ReadHistory& history);

        /// @brief 両スレッドのルートを同じ列で並べ、子は親の配下で並べ替える
        void Sort(SortColumn column, bool ascending);

        /// @brief 構築した表示データ。描画側は読むだけ
        struct Result
        {
            std::array<ThreadDetails, 4> threads;               // ProfileThreadKindの添字。Workerは全ワーカーの合算
            std::vector<HierarchyRoot> hierarchyRoots;
            std::vector<TimelineItem> timeline;
            std::array<std::uint32_t, 4> timelineLaneCounts{};  // ProfileThreadKindの添字。Workerは使わない
            std::vector<std::uint32_t> workerLaneCounts;        // ワーカーごとのTimelineの深さ
            double durationMs = 0.0;
            double historyStartMs = 0.0;
            double historyEndMs = 0.0;
        };

        /// @brief 構築した表示データを、次の構築か並べ替えまで借用する
        const Result& GetResult() const noexcept { return m_result; }

        std::uint64_t GetRevision() const { return m_revision; }

    private:
        Result m_result;
        std::uint64_t m_revision = 0;
        ProfileClock::time_point m_timelineOrigin{};
        std::uint64_t m_timelineFrameId = 0;
        std::uint64_t m_historyScopeRevision = 0;
        double m_timelineViewStartMs = 0.0;
        double m_timelineViewEndMs = 0.0;
        bool m_timelineViewCached = false;

        // 選択フレームのMain・Renderの実時間を含む範囲でTimelineを初期化する
        void ResetTimeline(const FrameRecord& selectedFrame);
        // 提出済みのスレッドから、Timelineの範囲に重なるScopeを追加する
        void AppendTimelineFrame(const FrameRecord& frame);
        // 階層を維持したまま、指定スレッドの各親の子を指定列で並べ替える
        void Sort(ProfileThreadKind thread, SortColumn column, bool ascending);

        template<class Event, class Duration>
        void BuildHierarchyScopes(ThreadDetails& details, const std::vector<Event>& scopes, Duration duration);

        template<class Category>
        void AppendTimelineThread(std::uint64_t frameId, ProfileThreadKind thread, const ThreadFrameRecord<Category>& frame);
        // ワーカー1人の、表示範囲に重なるジョブの区間を追加する
        void AppendTimelineWorker(std::uint64_t frameId, std::uint32_t worker, const WorkerFrameRecord& record);
    };
}

#endif // _PROFILER_DETAILS_BUILDER_H_
