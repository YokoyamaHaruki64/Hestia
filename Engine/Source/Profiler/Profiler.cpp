/*=============================================================================

 File   : Profiler.cpp
 Desc   : スレッド別の計測をフレームIDで合流させる

------------------------------------------------------------------------------

 Date   : 2026/12/17
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Profiler/Profiler.h"

#if HESTIA_PROFILER_ENABLED
#include <algorithm>
#include <cassert>
#include <memory>
#include <numeric>
#include <unordered_set>
#include <utility>

namespace Hestia
{
    namespace
    {
        struct ThreadContext
        {
            ProfileThreadKind m_thread{};
            std::uint64_t m_activeFrameId = 0;
            ProfileClock::time_point m_start;
            std::array<float, static_cast<std::size_t>(RenderBreakdownCategory::Count)> m_breakdown{};
            std::vector<ScopeEvent> m_scopes;
            std::uint16_t m_currentScope = NO_PARENT_SCOPE;
            std::uint8_t m_section = NO_BREAKDOWN_SECTION;
            std::vector<RenderStats> m_renderStats;
            std::size_t m_currentStats = NO_RENDER_STATS;
        };

        struct ProfilerCore
        {
            std::mutex m_mutex;
            std::vector<std::unique_ptr<ThreadContext>> m_threads;
            std::unordered_set<std::string> m_scopeNames;
            std::array<FrameRecord, HISTORY_SIZE> m_history;
            std::uint64_t m_firstRetained = 1;
            std::uint64_t m_oldest = 0;
            std::uint64_t m_newest = 0;
            std::uint64_t m_revision = 0;
            std::uint64_t m_scopeRevision = 0;
            std::uint64_t m_session = 0;

            FrameRecord& Slot(std::uint64_t frameId) { return m_history[frameId % HISTORY_SIZE]; }
        };

        std::unique_ptr<ProfilerCore> g_core;
        thread_local ThreadContext* g_context = nullptr;

        ThreadContext* ActiveContext()
        {
            return g_context && g_context->m_activeFrameId != 0 ? g_context : nullptr;
        }

        void BeginFrame(ProfileThreadKind thread, std::uint64_t frameId)
        {
            if (frameId == 0)
            {
                if (g_context)
                    g_context->m_activeFrameId = 0;
                return;
            }
            if (!g_core)
                return;

            // 登録後の記録バッファは所属スレッドだけが更新する
            if (!g_context)
            {
                std::lock_guard lock(g_core->m_mutex);
                auto context = std::make_unique<ThreadContext>();
                g_context = context.get();
                g_core->m_threads.push_back(std::move(context));
            }

            auto& context = *g_context;
            context.m_thread = thread;
            context.m_activeFrameId = frameId;
            context.m_start = ProfileClock::now();
            context.m_breakdown.fill(0.0f);
            context.m_scopes.clear();
            context.m_currentScope = NO_PARENT_SCOPE;
            context.m_section = NO_BREAKDOWN_SECTION;
            context.m_renderStats.clear();
            context.m_currentStats = NO_RENDER_STATS;
        }

        template<class Category>
        void StoreThread(ThreadContext& context, ThreadFrameRecord<Category>& target, ProfileClock::time_point end)
        {
            // 排他区間と実測時間の差をOthersとし、末尾の待機区間をCPU処理時間から除く
            target.m_start = context.m_start;
            target.m_end = end;
            target.m_totalMs = std::chrono::duration<float, std::milli>(end - context.m_start).count();
            std::copy_n(context.m_breakdown.begin(), target.m_breakdown.size(), target.m_breakdown.begin());
            const float sum = std::accumulate(target.m_breakdown.begin(), target.m_breakdown.end(), 0.0f);
            target.m_breakdown[static_cast<std::size_t>(Category::Others)] = std::max(0.0f, target.m_totalMs - sum);
            target.m_workMs = std::max(0.0f, target.m_totalMs - target.m_breakdown.back());
            target.m_scopes.swap(context.m_scopes);
        }

        void Accumulate(RenderCounters& total, const RenderCounters& counters)
        {
            total.m_drawCalls += counters.m_drawCalls;
            total.m_batches += counters.m_batches;
            total.m_instances += counters.m_instances;
            total.m_triangles += counters.m_triangles;
            total.m_vertices += counters.m_vertices;
        }

        void Accumulate(CullingCounters& total, const CullingCounters& counters)
        {
            total.m_staticCandidates += counters.m_staticCandidates;
            total.m_staticVisible += counters.m_staticVisible;
            total.m_dynamicCandidates += counters.m_dynamicCandidates;
            total.m_dynamicVisible += counters.m_dynamicVisible;
        }

        void StoreRenderStats(ThreadContext& context, FrameRecord& record)
        {
            record.m_renderStats.swap(context.m_renderStats);
            record.m_renderTotal = {};
            record.m_cullingTotal = {};

            // 直接値を一度だけ合計し、逆順で子の合計を親へ伝播する
            for (const auto& stats : record.m_renderStats)
            {
                Accumulate(record.m_renderTotal, stats.m_render);
                Accumulate(record.m_cullingTotal, stats.m_culling);
            }
            for (auto i = record.m_renderStats.size(); i > 0; --i)
            {
                const auto& stats = record.m_renderStats[i - 1];
                if (stats.m_parentIndex == NO_RENDER_STATS)
                    continue;
                auto& parent = record.m_renderStats[stats.m_parentIndex];
                Accumulate(parent.m_render, stats.m_render);
                Accumulate(parent.m_culling, stats.m_culling);
            }
        }

        void EndFrame(ProfileThreadKind thread)
        {
            auto* context = ActiveContext();
            if (!context || context->m_thread != thread)
                return;

            const auto end = ProfileClock::now();
            const auto frameId = std::exchange(context->m_activeFrameId, 0);
            std::lock_guard lock(g_core->m_mutex);
            auto& record = g_core->Slot(frameId);
            if (record.m_frameId != frameId || frameId < g_core->m_firstRetained)
                return;

            if (thread == ProfileThreadKind::Main)
            {
                StoreThread(*context, record.m_main, end);
                record.m_validFlags |= static_cast<std::uint8_t>(FrameValidFlags::Main);
            }
            else
            {
                StoreThread(*context, record.m_render, end);
                StoreRenderStats(*context, record);
                record.m_validFlags |= static_cast<std::uint8_t>(FrameValidFlags::Render);
            }

            // Timelineは片方のスレッドが提出した時点で参照できる
            ++g_core->m_scopeRevision;

            // 遅れて完成したフレームも同じIDのスロットへ公開する
            if (record.IsComplete())
            {
                if (g_core->m_oldest == 0 || frameId < g_core->m_oldest)
                    g_core->m_oldest = frameId;
                g_core->m_newest = std::max(g_core->m_newest, frameId);
                ++g_core->m_revision;
            }
        }

        constexpr const char* MAIN_NAMES[] = { "Fixed Update", "ECS", "Script",
            "Editor UI", "Frame End", "Others", "Render Wait" };
        constexpr const char* RENDER_NAMES[] = { "Sync Commands", "Culling", "Build / Sort",
            "Record / Submit", "Overlay Render", "Others", "GPU Wait" };
        static_assert(std::size(MAIN_NAMES) == static_cast<std::size_t>(MainBreakdownCategory::Count));
        static_assert(std::size(RENDER_NAMES) == static_cast<std::size_t>(RenderBreakdownCategory::Count));
        static_assert(std::size(MAIN_NAMES) <= std::size(RENDER_NAMES));
    }

    void Profiler::Initialize()
    {
        assert(!g_core);
        g_core = std::make_unique<ProfilerCore>();
    }

    void Profiler::Shutdown()
    {
        g_context = nullptr;
        g_core.reset();
    }

    void Profiler::Reset()
    {
        if (!g_core)
            return;

        std::lock_guard lock(g_core->m_mutex);
        for (auto& record : g_core->m_history)
            record.m_frameId = 0;
        g_core->m_oldest = 0;
        g_core->m_newest = 0;
        ++g_core->m_revision;
        ++g_core->m_scopeRevision;
        ++g_core->m_session;
    }

    void Profiler::BeginMainFrame(std::uint64_t frameId)
    {
        if (!g_core)
            return;

        if (frameId != 0)
        {
            // Render側はMainが予約したIDにのみ書き込める
            std::lock_guard lock(g_core->m_mutex);
            auto& record = g_core->Slot(frameId);
            record.m_frameId = frameId;
            record.m_validFlags = 0;
            record.m_frameTimeMs = 0.0f;
            const auto firstRetained = frameId >= HISTORY_SIZE ? frameId - HISTORY_SIZE + 1 : 1;
            if (firstRetained > g_core->m_firstRetained)
                ++g_core->m_scopeRevision;
            g_core->m_firstRetained = firstRetained;

            // 範囲が進んだ場合は公開済みの先頭を次の有効なレコードへ移す
            if (g_core->m_oldest != 0 && g_core->m_oldest < g_core->m_firstRetained)
            {
                auto first = g_core->m_firstRetained;
                while (first <= g_core->m_newest &&
                    (g_core->Slot(first).m_frameId != first || !g_core->Slot(first).IsComplete()))
                    ++first;
                if (first > g_core->m_newest)
                    g_core->m_oldest = g_core->m_newest = 0;
                else
                    g_core->m_oldest = first;
                ++g_core->m_revision;
            }
        }
        BeginFrame(ProfileThreadKind::Main, frameId);
    }

    void Profiler::EndMainFrame() { EndFrame(ProfileThreadKind::Main); }

    void Profiler::SetFrameInterval(std::uint64_t frameId, float seconds)
    {
        if (!g_core || frameId == 0)
            return;

        std::lock_guard lock(g_core->m_mutex);
        auto& record = g_core->Slot(frameId);
        if (record.m_frameId == frameId)
        {
            record.m_frameTimeMs = seconds * 1000.0f;
            if (record.IsComplete())
                ++g_core->m_revision;
        }
    }

    void Profiler::BeginRenderFrame(std::uint64_t frameId) { BeginFrame(ProfileThreadKind::Render, frameId); }
    void Profiler::EndRenderFrame() { EndFrame(ProfileThreadKind::Render); }

    const char* Profiler::RegisterScopeName(std::string_view name)
    {
        if (!g_core || name.empty())
            return "ECS Process";

        std::lock_guard lock(g_core->m_mutex);
        return g_core->m_scopeNames.emplace(name).first->c_str();
    }

    Profiler::ReadHistory::ReadHistory()
    {
        if (g_core)
            m_lock = std::unique_lock(g_core->m_mutex);
    }

    const FrameRecord* Profiler::ReadHistory::Find(std::uint64_t frameId) const
    {
        if (!m_lock || frameId < g_core->m_firstRetained)
            return nullptr;
        const auto& record = g_core->Slot(frameId);
        return record.m_frameId == frameId && record.IsComplete() ? &record : nullptr;
    }

    void Profiler::ReadHistory::ForEachSubmittedFrame(const std::function<void(const FrameRecord&)>& visit) const
    {
        if (!m_lock)
            return;

        // 保持範囲外や、予約しただけで未提出のスロットは除外する
        for (const auto& record : g_core->m_history)
        {
            if (record.m_frameId >= g_core->m_firstRetained && record.m_validFlags != 0)
                visit(record);
        }
    }

    std::uint64_t Profiler::ReadHistory::GetScopeRevision() const { return m_lock ? g_core->m_scopeRevision : 0; }

    std::uint64_t Profiler::ReadHistory::GetOldestFrameId() const { return m_lock ? g_core->m_oldest : 0; }
    std::uint64_t Profiler::ReadHistory::GetNewestFrameId() const { return m_lock ? g_core->m_newest : 0; }
    std::uint64_t Profiler::ReadHistory::GetRevision() const { return m_lock ? g_core->m_revision : 0; }
    std::uint64_t Profiler::ReadHistory::GetSession() const { return m_lock ? g_core->m_session : 0; }

    Profiler::Scope::Scope(const char* name)
    {
        if (ActiveContext())
            Begin(name, ProfileClock::now(), g_context->m_section);
    }

    Profiler::Scope::~Scope()
    {
        if (m_index != NO_PARENT_SCOPE)
            End(ProfileClock::now());
    }

    void Profiler::Scope::Begin(const char* name, ProfileClock::time_point start, std::uint8_t section)
    {
        auto& context = *g_context;
        if (context.m_scopes.size() >= NO_PARENT_SCOPE)
            return;

        // 親と開いている区間を添字で保持し、配列の再確保後も参照できるようにする
        const auto parent = context.m_currentScope;
        const auto depth = parent == NO_PARENT_SCOPE ? 0 : context.m_scopes[parent].m_depth + 1;
        m_index = static_cast<std::uint16_t>(context.m_scopes.size());
        context.m_scopes.push_back({ name, start, start, parent, static_cast<std::uint16_t>(depth), section });
        context.m_currentScope = m_index;
    }

    void Profiler::Scope::End(ProfileClock::time_point end)
    {
        if (m_index == NO_PARENT_SCOPE)
            return;
        auto& event = g_context->m_scopes[m_index];
        event.m_end = end;
        g_context->m_currentScope = event.m_parentIndex;
        m_index = NO_PARENT_SCOPE;
    }

    Profiler::BreakdownScope::BreakdownScope(MainBreakdownCategory category)
    {
        const auto index = static_cast<std::uint8_t>(category);
        Begin(ProfileThreadKind::Main, index, MAIN_NAMES[index]);
    }

    Profiler::BreakdownScope::BreakdownScope(RenderBreakdownCategory category)
    {
        const auto index = static_cast<std::uint8_t>(category);
        Begin(ProfileThreadKind::Render, index, RENDER_NAMES[index]);
    }

    void Profiler::BreakdownScope::Begin(ProfileThreadKind thread, std::uint8_t section, const char* name)
    {
        const auto* context = ActiveContext();
        if (!context || context->m_thread != thread)
            return;

        assert(context->m_section == NO_BREAKDOWN_SECTION);
        m_section = section;
        g_context->m_section = section;
        m_start = ProfileClock::now();
#if HESTIA_PROFILE_SCOPES
        m_scope.Begin(name, m_start, section);
#else
        (void)name;
#endif
    }

    Profiler::BreakdownScope::~BreakdownScope()
    {
        if (m_section == NO_BREAKDOWN_SECTION)
            return;

        const auto end = ProfileClock::now();
        m_scope.End(end);
        g_context->m_breakdown[m_section] += std::chrono::duration<float, std::milli>(end - m_start).count();
        g_context->m_section = NO_BREAKDOWN_SECTION;
    }

    Profiler::RenderStatsScope::RenderStatsScope(std::string_view name, RenderStatsKind kind)
    {
        auto* context = ActiveContext();
        if (!context || context->m_thread != ProfileThreadKind::Render)
            return;

        m_index = context->m_renderStats.size();
        context->m_renderStats.push_back({ std::string(name), kind, context->m_currentStats });
        context->m_currentStats = m_index;
    }

    Profiler::RenderStatsScope::~RenderStatsScope()
    {
        if (m_index != NO_RENDER_STATS)
            g_context->m_currentStats = g_context->m_renderStats[m_index].m_parentIndex;
    }

    bool Profiler::IsRecordingRenderStats()
    {
        const auto* context = ActiveContext();
        return context && context->m_currentStats != NO_RENDER_STATS;
    }

    void Profiler::SubmitRenderCounters(const RenderCounters& counters)
    {
        auto* context = ActiveContext();
        if (context && context->m_currentStats != NO_RENDER_STATS)
            Accumulate(context->m_renderStats[context->m_currentStats].m_render, counters);
    }

    void Profiler::SubmitCullingCounters(const CullingCounters& counters)
    {
        auto* context = ActiveContext();
        if (context && context->m_currentStats != NO_RENDER_STATS)
            Accumulate(context->m_renderStats[context->m_currentStats].m_culling, counters);
    }
}
#endif
