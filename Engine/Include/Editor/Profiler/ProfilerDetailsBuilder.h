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
        enum class SortColumn { Name, TotalMs, SelfMs, TotalPercent, SelfPercent, Calls };

        struct HierarchyNode
        {
            std::string_view m_name;
            double m_totalMs = 0.0;
            double m_selfMs = 0.0;
            std::uint32_t m_calls = 0;
            std::vector<std::size_t> m_children;
        };

        struct ThreadDetails
        {
            std::vector<HierarchyNode> m_nodes;
            std::vector<std::size_t> m_roots;
            double m_totalMs = 0.0;
        };

        struct HierarchyRoot
        {
            ProfileThreadKind m_thread;
            std::size_t m_nodeIndex;
        };

        struct TimelineItem
        {
            std::string_view m_name;
            double m_startMs;
            double m_endMs;
            std::uint16_t m_depth;
            std::uint8_t m_section;
            ProfileThreadKind m_thread;
            std::uint64_t m_frameId;
        };

        /// @brief 選択フレーム内の同じ親・同じ名前の区間を集約する
        /// @note ScopeEventの名前はProfilerが所有する
        void BuildHierarchy(const FrameRecord& frame);

        /// @brief 選択フレームのGPU階層と相対時刻のTimelineを構築する
        void BuildGpuDetails(const FrameRecord& frame);

        /// @brief 選択フレームのMain・Renderの実時間を含む範囲でTimelineを初期化する
        void ResetTimeline(const FrameRecord& selectedFrame);

        /// @brief 選択フレームの原点と履歴全体の移動可能範囲を更新する
        void PrepareTimeline(const FrameRecord& selectedFrame, const Profiler::ReadHistory& history);

        /// @brief 共通原点からの相対時刻で、表示範囲に重なるScopeを取り直す
        void UpdateTimelineView(double startMs, double endMs, const Profiler::ReadHistory& history);

        /// @brief 提出済みのスレッドから、Timelineの範囲に重なるScopeを追加する
        void AppendTimelineFrame(const FrameRecord& frame);

        /// @brief 階層を維持したまま、各親の子を指定列で並べ替える
        void Sort(ProfileThreadKind thread, SortColumn column, bool ascending);

        /// @brief 両スレッドのルートを同じ列で並べ、子は親の配下で並べ替える
        void Sort(SortColumn column, bool ascending);

        std::array<ThreadDetails, 3> m_threads;
        std::vector<HierarchyRoot> m_hierarchyRoots;
        std::vector<TimelineItem> m_timeline;
        std::array<std::uint32_t, 3> m_timelineLaneCounts{};
        double m_durationMs = 0.0;
        double m_historyStartMs = 0.0;
        double m_historyEndMs = 0.0;

        std::uint64_t GetRevision() const { return m_revision; }

    private:
        std::uint64_t m_revision = 0;
        ProfileClock::time_point m_timelineOrigin{};
        std::uint64_t m_timelineFrameId = 0;
        std::uint64_t m_historyScopeRevision = 0;
        double m_timelineViewStartMs = 0.0;
        double m_timelineViewEndMs = 0.0;
        bool m_timelineViewCached = false;

        template<class Event, class Duration>
        void BuildHierarchyScopes(ThreadDetails& details, const std::vector<Event>& scopes, Duration duration);

        template<class Category>
        void AppendTimelineThread(std::uint64_t frameId, ProfileThreadKind thread, const ThreadFrameRecord<Category>& frame);
    };
}

#endif // _PROFILER_DETAILS_BUILDER_H_
