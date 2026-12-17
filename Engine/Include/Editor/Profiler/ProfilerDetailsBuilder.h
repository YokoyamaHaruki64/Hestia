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

#include "Profiler/ProfilerTypes.h"

namespace Hestia
{
    /// @brief 確定フレームを選択したときにだけ構築する詳細表示データ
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
            std::uint32_t m_laneCount = 0;
        };

        struct TimelineItem
        {
            std::string_view m_name;
            double m_startMs;
            double m_endMs;
            std::uint16_t m_depth;
            std::uint8_t m_section;
            ProfileThreadKind m_thread;
        };

        /// @brief 同じ親の同名区間をまとめ、両スレッドの時刻を共通原点へ変換する
        /// @note ScopeEventの名前はProfilerが所有する
        void Build(const FrameRecord& frame);

        /// @brief 階層を維持したまま、各親の子を指定列で並べ替える
        void Sort(ProfileThreadKind thread, SortColumn column, bool ascending);

        std::array<ThreadDetails, 2> m_threads;
        std::vector<TimelineItem> m_timeline;
        double m_durationMs = 0.0;

        std::uint64_t GetRevision() const { return m_revision; }

    private:
        std::uint64_t m_revision = 0;

        template<class Category>
        void BuildThread(ProfileThreadKind thread, const ThreadFrameRecord<Category>& frame,
            ProfileClock::time_point origin);
    };
}

#endif // _PROFILER_DETAILS_BUILDER_H_
