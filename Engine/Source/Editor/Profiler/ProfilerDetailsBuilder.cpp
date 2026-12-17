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
    }

    void ProfilerDetailsBuilder::Build(const FrameRecord& frame)
    {
        for (auto& thread : m_threads)
        {
            thread.m_nodes.clear();
            thread.m_roots.clear();
            thread.m_laneCount = 0;
        }
        m_timeline.clear();
        ++m_revision;

        // Renderが先行した場合も含め、どちらのスレッドも同じ時刻を原点とする
        const auto origin = std::min(frame.m_main.m_start, frame.m_render.m_start);
        m_durationMs = Milliseconds(std::max(frame.m_main.m_end, frame.m_render.m_end) - origin);
        BuildThread(ProfileThreadKind::Main, frame.m_main, origin);
        BuildThread(ProfileThreadKind::Render, frame.m_render, origin);
    }

    void ProfilerDetailsBuilder::Sort(ProfileThreadKind thread, SortColumn column, bool ascending)
    {
        auto& details = m_threads[static_cast<std::size_t>(thread)];
        const auto compare = [&](std::size_t left, std::size_t right)
        {
            const auto& a = details.m_nodes[left];
            const auto& b = details.m_nodes[right];

            // 割合はスレッド内で同一の分母を使うため、時間列と同じ順序になる
            switch (column)
            {
            case SortColumn::Name: return ascending ? a.m_name < b.m_name : b.m_name < a.m_name;
            case SortColumn::TotalMs:
            case SortColumn::TotalPercent: return ascending ? a.m_totalMs < b.m_totalMs : b.m_totalMs < a.m_totalMs;
            case SortColumn::SelfMs:
            case SortColumn::SelfPercent: return ascending ? a.m_selfMs < b.m_selfMs : b.m_selfMs < a.m_selfMs;
            case SortColumn::Calls: return ascending ? a.m_calls < b.m_calls : b.m_calls < a.m_calls;
            }
            return false;
        };
        std::ranges::stable_sort(details.m_roots, compare);
        for (auto& node : details.m_nodes)
            std::ranges::stable_sort(node.m_children, compare);
    }

    template<class Category>
    void ProfilerDetailsBuilder::BuildThread(ProfileThreadKind thread, const ThreadFrameRecord<Category>& frame,
        ProfileClock::time_point origin)
    {
        auto& details = m_threads[static_cast<std::size_t>(thread)];
        details.m_totalMs = Milliseconds(frame.m_end - frame.m_start);

        // 親の集約先と名前をキーにし、異なる親の同名イベントは別ノードへ残す
        constexpr auto root = std::numeric_limits<std::size_t>::max();
        std::map<std::pair<std::size_t, std::string_view>, std::size_t> nodes;
        std::vector<std::size_t> eventNodes;
        eventNodes.reserve(frame.m_scopes.size());
        for (const auto& event : frame.m_scopes)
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
            const double durationMs = Milliseconds(event.m_end - event.m_start);
            auto& node = details.m_nodes[index];
            node.m_totalMs += durationMs;
            node.m_selfMs += durationMs;
            ++node.m_calls;
            if (parent != root)
                details.m_nodes[parent].m_selfMs -= durationMs;
            eventNodes.push_back(index);

            details.m_laneCount = std::max(details.m_laneCount, static_cast<std::uint32_t>(event.m_depth) + 1);
            m_timeline.push_back({ event.m_name, Milliseconds(event.m_start - origin),
                Milliseconds(event.m_end - origin), event.m_depth, event.m_section, thread });
        }
    }
}
