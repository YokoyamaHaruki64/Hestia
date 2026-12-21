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
            const auto& a = left.nodes[leftIndex];
            const auto& b = right.nodes[rightIndex];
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
            case SortColumn::Name: return less(a.name, b.name);
            case SortColumn::TotalMs: return less(a.totalMs, b.totalMs);
            case SortColumn::SelfMs: return less(a.selfMs, b.selfMs);
            case SortColumn::TotalPercent:
                return less(fraction(a.totalMs, left.totalMs), fraction(b.totalMs, right.totalMs));
            case SortColumn::SelfPercent:
                return less(fraction(a.selfMs, left.totalMs), fraction(b.selfMs, right.totalMs));
            case SortColumn::Calls: return less(a.calls, b.calls);
            case SortColumn::AvgMs:
                return less(a.calls ? a.totalMs / a.calls : 0.0, b.calls ? b.totalMs / b.calls : 0.0);
            case SortColumn::MaxMs: return less(a.maxMs, b.maxMs);
            }
            return false;
        }
    }

    void ProfilerDetailsBuilder::BuildHierarchy(const FrameRecord& frame)
    {
        for (auto& thread : m_result.threads)
        {
            thread.nodes.clear();
            thread.roots.clear();
        }
        ++m_revision;

        // 親子関係と件数は選択ID内のScopeだけで集約する
        const auto build = [this](ProfileThreadKind thread, const auto& source)
        {
            auto& details = m_result.threads[static_cast<std::size_t>(thread)];
            details.totalMs = Milliseconds(source.end - source.start);
            BuildHierarchyScopes(details, source.scopes,
                [](const ScopeEvent& event) { return Milliseconds(event.end - event.start); });
        };
        build(ProfileThreadKind::Main, frame.main);
        build(ProfileThreadKind::Render, frame.render);

        // ワーカーは全員分を1つの配列につなぎ、同じ名前のジョブをワーカーをまたいで集約する
        // 割合の分母は、このフレームに帰属するジョブの実行時間の合計とする
        auto& workers = m_result.threads[static_cast<std::size_t>(ProfileThreadKind::Worker)];
        workers.totalMs = 0.0;
        std::vector<ScopeEvent> workerScopes;
        for (const auto& worker : frame.workers)
        {
            // 親の添字は16bitのため、つないだ配列が上限を超える分は集約しない
            const auto base = workerScopes.size();
            if (base + worker.scopes.size() >= NO_PARENT_SCOPE)
                break;
            for (auto event : worker.scopes)
            {
                if (event.parentIndex != NO_PARENT_SCOPE)
                    event.parentIndex = static_cast<std::uint16_t>(event.parentIndex + base);
                workerScopes.push_back(event);
            }
            workers.totalMs += worker.busyMs;
        }
        BuildHierarchyScopes(workers, workerScopes,
            [](const ScopeEvent& event) { return Milliseconds(event.end - event.start); });

        // ルートを1つの表に並べられるよう、各スレッドへの参照をまとめる
        m_result.hierarchyRoots.clear();
        for (const auto thread : { ProfileThreadKind::Main, ProfileThreadKind::Render, ProfileThreadKind::Worker })
        {
            for (const auto root : m_result.threads[static_cast<std::size_t>(thread)].roots)
                m_result.hierarchyRoots.push_back({ thread, root });
        }
    }

    void ProfilerDetailsBuilder::BuildGpuDetails(const FrameRecord& frame)
    {
        constexpr auto gpuIndex = static_cast<std::size_t>(ProfileThreadKind::Gpu);
        auto& details = m_result.threads[gpuIndex];
        details.nodes.clear();
        details.roots.clear();
        m_result.hierarchyRoots.clear();
        m_result.timeline.clear();
        m_result.timelineLaneCounts.fill(0);
        m_result.durationMs = details.totalMs = 0.0;
        ++m_revision;
        if (!frame.HasGpu())
            return;

        // 選択フレームのGPU時刻を使い、CPUクロックとは独立した軸に配置する
        m_result.durationMs = details.totalMs = frame.gpu.totalMs;
        BuildHierarchyScopes(details, frame.gpu.scopes,
            [](const GpuScopeEvent& event) { return event.endMs - event.startMs; });
        for (const auto root : details.roots)
            m_result.hierarchyRoots.push_back({ ProfileThreadKind::Gpu, root });
        for (const auto& event : frame.gpu.scopes)
        {
            auto& lanes = m_result.timelineLaneCounts[gpuIndex];
            lanes = std::max(lanes, static_cast<std::uint32_t>(event.depth) + 1);
            m_result.timeline.push_back({ event.name, event.startMs, event.endMs, event.depth,
                event.section, ProfileThreadKind::Gpu, frame.frameId });
        }
    }

    void ProfilerDetailsBuilder::ResetTimeline(const FrameRecord& selectedFrame)
    {
        // 選択IDの始点を、前後へ移動したときにも共通原点として使う
        m_timelineFrameId = selectedFrame.frameId;
        m_timelineOrigin = std::min(selectedFrame.main.start, selectedFrame.render.start);
        const auto end = std::max(selectedFrame.main.end, selectedFrame.render.end);
        m_result.durationMs = Milliseconds(end - m_timelineOrigin);
        m_timelineViewStartMs = m_result.historyStartMs = 0.0;
        m_timelineViewEndMs = m_result.historyEndMs = m_result.durationMs;
        m_historyScopeRevision = 0;
        m_timelineViewCached = false;
        m_result.timeline.clear();
        m_result.timelineLaneCounts.fill(0);
    }

    void ProfilerDetailsBuilder::PrepareTimeline(const FrameRecord& selectedFrame, const Profiler::ReadHistory& history)
    {
        const auto revision = history.GetScopeRevision();
        const bool frameChanged = m_timelineFrameId != selectedFrame.frameId;
        if (!frameChanged && m_historyScopeRevision == revision)
            return;

        if (frameChanged)
            ResetTimeline(selectedFrame);

        // 記録終了済みの各スレッドの端点で、移動できる範囲を決める
        m_result.historyStartMs = 0.0;
        m_result.historyEndMs = m_result.durationMs;
        history.ForEachSubmittedFrame([this](const FrameRecord& frame)
        {
            const auto include = [this](const auto& thread)
            {
                m_result.historyStartMs = std::min(m_result.historyStartMs, Milliseconds(thread.start - m_timelineOrigin));
                m_result.historyEndMs = std::max(m_result.historyEndMs, Milliseconds(thread.end - m_timelineOrigin));
            };
            if (frame.validFlags & static_cast<std::uint8_t>(FrameValidFlags::Main))
                include(frame.main);
            if (frame.validFlags & static_cast<std::uint8_t>(FrameValidFlags::Render))
                include(frame.render);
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
        m_result.timeline.clear();
        m_result.timelineLaneCounts.fill(0);
        m_result.workerLaneCounts.assign(history.GetJobSystemInfo().workerCount, 0);
        history.ForEachSubmittedFrame([this](const FrameRecord& frame) { AppendTimelineFrame(frame); });
        m_timelineViewCached = true;
    }

    void ProfilerDetailsBuilder::AppendTimelineFrame(const FrameRecord& frame)
    {
        // スロットに残っている以前のデータを拾わないよう、提出済みの区間だけを使う
        if (frame.validFlags & static_cast<std::uint8_t>(FrameValidFlags::Main))
            AppendTimelineThread(frame.frameId, ProfileThreadKind::Main, frame.main);
        if (frame.validFlags & static_cast<std::uint8_t>(FrameValidFlags::Render))
            AppendTimelineThread(frame.frameId, ProfileThreadKind::Render, frame.render);

        // ワーカーは提出済みのビットを持たないため、予約時に空にした記録先へ届いた分をそのまま使う
        const auto workerCount = std::min(frame.workers.size(), m_result.workerLaneCounts.size());
        for (std::size_t worker = 0; worker < workerCount; ++worker)
            AppendTimelineWorker(frame.frameId, static_cast<std::uint32_t>(worker), frame.workers[worker]);
    }

    void ProfilerDetailsBuilder::AppendTimelineWorker(std::uint64_t frameId, std::uint32_t worker,
        const WorkerFrameRecord& record)
    {
        // ジョブの情報は根のScopeの添字の昇順に並ぶため、Scopeを先頭から走査しながら対応を進める
        auto& lanes = m_result.workerLaneCounts[worker];
        std::size_t job = 0;
        for (std::size_t i = 0; i < record.scopes.size(); ++i)
        {
            while (job < record.jobs.size() && record.jobs[job].scopeIndex < i)
                ++job;

            const auto& event = record.scopes[i];
            const double start = Milliseconds(event.start - m_timelineOrigin);
            const double end = Milliseconds(event.end - m_timelineOrigin);
            if (end <= m_timelineViewStartMs || start >= m_timelineViewEndMs)
                continue;

            lanes = std::max(lanes, static_cast<std::uint32_t>(event.depth) + 1);
            TimelineItem item{ event.name, start, end, event.depth, event.section, ProfileThreadKind::Worker, frameId, worker };
            if (job < record.jobs.size() && record.jobs[job].scopeIndex == i)
            {
                item.queueWaitMs = record.jobs[job].queueWaitMs;
                item.stolen = record.jobs[job].stolen;
                item.hasJobInfo = true;
            }
            m_result.timeline.push_back(item);
        }
    }

    void ProfilerDetailsBuilder::Sort(ProfileThreadKind thread, SortColumn column, bool ascending)
    {
        auto& details = m_result.threads[static_cast<std::size_t>(thread)];
        const auto compare = [&](std::size_t left, std::size_t right)
        {
            return CompareHierarchyNodes(details, left, details, right, column, ascending);
        };
        std::ranges::stable_sort(details.roots, compare);
        for (auto& node : details.nodes)
            std::ranges::stable_sort(node.children, compare);
    }

    void ProfilerDetailsBuilder::Sort(SortColumn column, bool ascending)
    {
        Sort(ProfileThreadKind::Main, column, ascending);
        Sort(ProfileThreadKind::Render, column, ascending);
        Sort(ProfileThreadKind::Gpu, column, ascending);
        Sort(ProfileThreadKind::Worker, column, ascending);

        // 各ルートの親子関係は維持し、ルート同士をスレッド横断で並べる
        std::ranges::stable_sort(m_result.hierarchyRoots, [&](const HierarchyRoot& left, const HierarchyRoot& right)
        {
            return CompareHierarchyNodes(m_result.threads[static_cast<std::size_t>(left.thread)], left.nodeIndex,
                m_result.threads[static_cast<std::size_t>(right.thread)], right.nodeIndex, column, ascending);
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
            const auto parent = event.parentIndex == NO_PARENT_SCOPE ? root : eventNodes[event.parentIndex];
            const auto [it, inserted] = nodes.try_emplace({ parent, event.name }, details.nodes.size());
            const auto index = it->second;
            if (inserted)
            {
                details.nodes.push_back({ event.name });
                auto& siblings = parent == root ? details.roots : details.nodes[parent].children;
                siblings.push_back(index);
            }

            // 直接の子の時間だけを引くと、孫を二重に差し引かない
            const double durationMs = duration(event);
            auto& node = details.nodes[index];
            node.totalMs += durationMs;
            node.selfMs += durationMs;
            node.maxMs = std::max(node.maxMs, durationMs);
            ++node.calls;
            if (parent != root)
                details.nodes[parent].selfMs -= durationMs;
            eventNodes.push_back(index);
        }
    }

    template<class Category>
    void ProfilerDetailsBuilder::AppendTimelineThread(std::uint64_t frameId, ProfileThreadKind thread,
        const ThreadFrameRecord<Category>& frame)
    {
        // 実時間が離れているフレームはScopeの配列を走査しない
        if (Milliseconds(frame.end - m_timelineOrigin) <= m_timelineViewStartMs ||
            Milliseconds(frame.start - m_timelineOrigin) >= m_timelineViewEndMs)
            return;

        auto& lanes = m_result.timelineLaneCounts[static_cast<std::size_t>(thread)];
        for (const auto& event : frame.scopes)
        {
            const double start = Milliseconds(event.start - m_timelineOrigin);
            const double end = Milliseconds(event.end - m_timelineOrigin);
            if (end <= m_timelineViewStartMs || start >= m_timelineViewEndMs)
                continue;

            // 端をまたぐ区間の実際の時刻を保持し、描画時に表示範囲で切り取る
            lanes = std::max(lanes, static_cast<std::uint32_t>(event.depth) + 1);
            m_result.timeline.push_back({ event.name, start, end, event.depth, event.section, thread, frameId });
        }
    }
}
