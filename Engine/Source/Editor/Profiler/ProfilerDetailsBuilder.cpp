/*=============================================================================

 File   : ProfilerDetailsBuilder.cpp
 Desc   : 親別スコープ集約と共通クロック上の区間配置

------------------------------------------------------------------------------

 Date   : 2026/12/17
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Editor/Profiler/ProfilerDetailsBuilder.h"

#include <algorithm>
#include <map>

namespace Hestia
{
    namespace
    {
        double Milliseconds(ProfileClock::duration duration)
        {
            return std::chrono::duration<double, std::milli>(duration).count();
        }

        bool CompareHierarchyNodes(const ProfilerDetailsBuilder::ThreadDetails& left, std::size_t leftIndex,
            const ProfilerDetailsBuilder::ThreadDetails& right, std::size_t rightIndex,
            ProfilerDetailsBuilder::SortColumn column, bool ascending)
        {
            using SortColumn = ProfilerDetailsBuilder::SortColumn;
            const auto& a = left.m_nodes[leftIndex];
            const auto& b = right.m_nodes[rightIndex];
            const auto less = [ascending](const auto& lhs, const auto& rhs)
            {
                return ascending ? lhs < rhs : rhs < lhs;
            };
            const auto fraction = [](double elapsed, double total)
            {
                return total > 0.0 ? elapsed / total : 0.0;
            };

            // 割合の分母は区間が属するスレッドの計測時間を使う
            switch (column)
            {
            case SortColumn::Name: return less(a.m_name, b.m_name);
            case SortColumn::TotalMs: return less(a.m_totalMs, b.m_totalMs);
            case SortColumn::SelfMs: return less(a.m_selfMs, b.m_selfMs);
            case SortColumn::TotalPercent:
                return less(fraction(a.m_totalMs, left.m_totalMs), fraction(b.m_totalMs, right.m_totalMs));
            case SortColumn::SelfPercent:
                return less(fraction(a.m_selfMs, left.m_totalMs), fraction(b.m_selfMs, right.m_totalMs));
            case SortColumn::Calls: return less(a.m_calls, b.m_calls);
            }
            return false;
        }
    }

    void ProfilerDetailsBuilder::BuildHierarchy(const FrameRecord& frame)
    {
        for (auto& thread : m_threads)
        {
            thread.m_nodes.clear();
            thread.m_roots.clear();
        }
        ++m_revision;

        // 親子関係と件数は選択ID内のScopeだけで集約する
        const auto build = [this](ProfileThreadKind thread, const auto& source)
        {
            auto& details = m_threads[static_cast<std::size_t>(thread)];
            details.m_totalMs = Milliseconds(source.m_end - source.m_start);
            BuildHierarchyScopes(details, source.m_scopes,
                [](const ScopeEvent& event) { return Milliseconds(event.m_end - event.m_start); });
        };
        build(ProfileThreadKind::Main, frame.m_main);
        build(ProfileThreadKind::Render, frame.m_render);

        // ルートを1つの表に並べられるよう、各スレッドへの参照をまとめる
        m_hierarchyRoots.clear();
        for (const auto thread : { ProfileThreadKind::Main, ProfileThreadKind::Render })
        {
            for (const auto root : m_threads[static_cast<std::size_t>(thread)].m_roots)
                m_hierarchyRoots.push_back({ thread, root });
        }
    }

    void ProfilerDetailsBuilder::BuildGpuDetails(const FrameRecord& frame)
    {
        constexpr auto gpuIndex = static_cast<std::size_t>(ProfileThreadKind::Gpu);
        auto& details = m_threads[gpuIndex];
        details.m_nodes.clear();
        details.m_roots.clear();
        m_hierarchyRoots.clear();
        m_timeline.clear();
        m_timelineLaneCounts.fill(0);
        m_durationMs = details.m_totalMs = 0.0;
        ++m_revision;
        if (!frame.HasGpu())
            return;

        // 選択フレームのGPU時刻を使い、CPUクロックとは独立した軸に配置する
        m_durationMs = details.m_totalMs = frame.m_gpu.m_totalMs;
        BuildHierarchyScopes(details, frame.m_gpu.m_scopes,
            [](const GpuScopeEvent& event) { return event.m_endMs - event.m_startMs; });
        for (const auto root : details.m_roots)
            m_hierarchyRoots.push_back({ ProfileThreadKind::Gpu, root });
        for (const auto& event : frame.m_gpu.m_scopes)
        {
            auto& lanes = m_timelineLaneCounts[gpuIndex];
            lanes = std::max(lanes, static_cast<std::uint32_t>(event.m_depth) + 1);
            m_timeline.push_back({ event.m_name, event.m_startMs, event.m_endMs, event.m_depth,
                event.m_section, ProfileThreadKind::Gpu, frame.m_frameId });
        }
    }

    void ProfilerDetailsBuilder::ResetTimeline(const FrameRecord& selectedFrame)
    {
        // 選択IDの始点を、前後へ移動したときにも共通原点として使う
        m_timelineFrameId = selectedFrame.m_frameId;
        m_timelineOrigin = std::min(selectedFrame.m_main.m_start, selectedFrame.m_render.m_start);
        const auto end = std::max(selectedFrame.m_main.m_end, selectedFrame.m_render.m_end);
        m_durationMs = Milliseconds(end - m_timelineOrigin);
        m_timelineViewStartMs = m_historyStartMs = 0.0;
        m_timelineViewEndMs = m_historyEndMs = m_durationMs;
        m_historyScopeRevision = 0;
        m_timelineViewCached = false;
        m_timeline.clear();
        m_timelineLaneCounts.fill(0);
    }

    void ProfilerDetailsBuilder::PrepareTimeline(const FrameRecord& selectedFrame, const Profiler::ReadHistory& history)
    {
        const auto revision = history.GetScopeRevision();
        const bool frameChanged = m_timelineFrameId != selectedFrame.m_frameId;
        if (!frameChanged && m_historyScopeRevision == revision)
            return;

        if (frameChanged)
            ResetTimeline(selectedFrame);

        // 記録終了済みの各スレッドの端点で、移動できる範囲を決める
        m_historyStartMs = 0.0;
        m_historyEndMs = m_durationMs;
        history.ForEachSubmittedFrame([this](const FrameRecord& frame)
        {
            const auto include = [this](const auto& thread)
            {
                m_historyStartMs = std::min(m_historyStartMs, Milliseconds(thread.m_start - m_timelineOrigin));
                m_historyEndMs = std::max(m_historyEndMs, Milliseconds(thread.m_end - m_timelineOrigin));
            };
            if (frame.m_validFlags & static_cast<std::uint8_t>(FrameValidFlags::Main))
                include(frame.m_main);
            if (frame.m_validFlags & static_cast<std::uint8_t>(FrameValidFlags::Render))
                include(frame.m_render);
        });
        m_historyScopeRevision = revision;
        m_timelineViewCached = false;
    }

    void ProfilerDetailsBuilder::UpdateTimelineView(double startMs, double endMs, const Profiler::ReadHistory& history)
    {
        if (m_timelineViewCached && m_timelineViewStartMs == startMs && m_timelineViewEndMs == endMs)
            return;

        // 保持履歴全体から、実際に表示する時間窓のScopeだけを取り出す
        m_timelineViewStartMs = startMs;
        m_timelineViewEndMs = endMs;
        m_timeline.clear();
        m_timelineLaneCounts.fill(0);
        history.ForEachSubmittedFrame([this](const FrameRecord& frame) { AppendTimelineFrame(frame); });
        m_timelineViewCached = true;
    }

    void ProfilerDetailsBuilder::AppendTimelineFrame(const FrameRecord& frame)
    {
        // スロットに残っている以前のデータを拾わないよう、提出済みの区間だけを使う
        if (frame.m_validFlags & static_cast<std::uint8_t>(FrameValidFlags::Main))
            AppendTimelineThread(frame.m_frameId, ProfileThreadKind::Main, frame.m_main);
        if (frame.m_validFlags & static_cast<std::uint8_t>(FrameValidFlags::Render))
            AppendTimelineThread(frame.m_frameId, ProfileThreadKind::Render, frame.m_render);
    }

    void ProfilerDetailsBuilder::Sort(ProfileThreadKind thread, SortColumn column, bool ascending)
    {
        auto& details = m_threads[static_cast<std::size_t>(thread)];
        const auto compare = [&](std::size_t left, std::size_t right)
        {
            return CompareHierarchyNodes(details, left, details, right, column, ascending);
        };
        std::ranges::stable_sort(details.m_roots, compare);
        for (auto& node : details.m_nodes)
            std::ranges::stable_sort(node.m_children, compare);
    }

    void ProfilerDetailsBuilder::Sort(SortColumn column, bool ascending)
    {
        Sort(ProfileThreadKind::Main, column, ascending);
        Sort(ProfileThreadKind::Render, column, ascending);
        Sort(ProfileThreadKind::Gpu, column, ascending);

        // 各ルートの親子関係は維持し、ルート同士をスレッド横断で並べる
        std::ranges::stable_sort(m_hierarchyRoots, [&](const HierarchyRoot& left, const HierarchyRoot& right)
        {
            return CompareHierarchyNodes(m_threads[static_cast<std::size_t>(left.m_thread)], left.m_nodeIndex,
                m_threads[static_cast<std::size_t>(right.m_thread)], right.m_nodeIndex, column, ascending);
        });
    }

    template<class Event, class Duration>
    void ProfilerDetailsBuilder::BuildHierarchyScopes(ThreadDetails& details,
        const std::vector<Event>& scopes, Duration duration)
    {

        // 親の集約先と名前をキーにし、異なる親の同名イベントは別ノードへ残す
        constexpr auto root = std::numeric_limits<std::size_t>::max();
        std::map<std::pair<std::size_t, std::string_view>, std::size_t> nodes;
        std::vector<std::size_t> eventNodes;
        eventNodes.reserve(scopes.size());
        for (const auto& event : scopes)
        {
            const auto parent = event.m_parentIndex == NO_PARENT_SCOPE ? root : eventNodes[event.m_parentIndex];
            const auto [it, inserted] = nodes.try_emplace({ parent, event.m_name }, details.m_nodes.size());
            const auto index = it->second;
            if (inserted)
            {
                details.m_nodes.push_back({ event.m_name });
                auto& siblings = parent == root ? details.m_roots : details.m_nodes[parent].m_children;
                siblings.push_back(index);
            }

            // 直接の子の時間だけを引くと、孫を二重に差し引かない
            const double durationMs = duration(event);
            auto& node = details.m_nodes[index];
            node.m_totalMs += durationMs;
            node.m_selfMs += durationMs;
            ++node.m_calls;
            if (parent != root)
                details.m_nodes[parent].m_selfMs -= durationMs;
            eventNodes.push_back(index);
        }
    }

    template<class Category>
    void ProfilerDetailsBuilder::AppendTimelineThread(std::uint64_t frameId, ProfileThreadKind thread,
        const ThreadFrameRecord<Category>& frame)
    {
        // 実時間が離れているフレームはScopeの配列を走査しない
        if (Milliseconds(frame.m_end - m_timelineOrigin) <= m_timelineViewStartMs ||
            Milliseconds(frame.m_start - m_timelineOrigin) >= m_timelineViewEndMs)
            return;

        auto& lanes = m_timelineLaneCounts[static_cast<std::size_t>(thread)];
        for (const auto& event : frame.m_scopes)
        {
            const double start = Milliseconds(event.m_start - m_timelineOrigin);
            const double end = Milliseconds(event.m_end - m_timelineOrigin);
            if (end <= m_timelineViewStartMs || start >= m_timelineViewEndMs)
                continue;

            // 端をまたぐ区間の実際の時刻を保持し、描画時に表示範囲で切り取る
            lanes = std::max(lanes, static_cast<std::uint32_t>(event.m_depth) + 1);
            m_timeline.push_back({ event.m_name, start, end, event.m_depth, event.m_section, thread, frameId });
        }
    }
}
