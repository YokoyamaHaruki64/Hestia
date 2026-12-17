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
#include <optional>
#include <psapi.h>
#include <unordered_set>
#include <utility>

namespace Hestia
{
    namespace
    {
        struct ThreadContext
        {
            ProfileThreadKind m_thread{};
            ProfileRecordMode m_mode = ProfileRecordMode::Off;
            std::uint64_t m_activeFrameId = 0;
            ProfileClock::time_point m_start;
            std::array<float, static_cast<std::size_t>(RenderBreakdownCategory::Count)> m_breakdown{};
            std::vector<ScopeEvent> m_scopes;
            std::uint16_t m_currentScope = NO_PARENT_SCOPE;
            std::uint8_t m_section = NO_BREAKDOWN_SECTION;
            std::vector<RenderStats> m_renderStats;
            std::size_t m_currentStats = NO_RENDER_STATS;
            std::optional<MemoryStats> m_memory;
            std::optional<EcsStats> m_ecs;
        };

        struct ProfilerCore
        {
            std::mutex m_mutex;
            std::vector<std::unique_ptr<ThreadContext>> m_threads;
            std::unordered_set<std::string> m_scopeNames;
            std::array<FrameRecord, HISTORY_SIZE> m_history;

            // 描画の2枠と準備中のMain Frameを受け、確定した最新の1枠だけを公開する
            std::array<FrameRecord, 3> m_livePending;
            FrameRecord m_liveRecord;
            ProfileRecordMode m_mode = ProfileRecordMode::Off;
            std::uint64_t m_firstLiveFrameId = 0;
            std::uint64_t m_lastLiveFrameId = 0;
            std::uint64_t m_liveGpuFrameId = 0;
            std::optional<float> m_liveGpuWorkMs;
            std::uint64_t m_firstRetained = 1;
            std::uint64_t m_oldest = 0;
            std::uint64_t m_newest = 0;
            std::uint64_t m_revision = 0;
            std::uint64_t m_scopeRevision = 0;
            std::uint64_t m_session = 0;

            FrameRecord& Slot(std::uint64_t frameId) { return m_history[frameId % HISTORY_SIZE]; }

            FrameRecord& LivePending(std::uint64_t frameId) { return m_livePending[frameId % m_livePending.size()]; }

            FrameRecord* FindFrame(std::uint64_t frameId, ProfileRecordMode mode)
            {
                if (frameId == 0 || mode == ProfileRecordMode::Off)
                    return nullptr;
                if (mode == ProfileRecordMode::FullHistory)
                {
                    auto& slot = Slot(frameId);
                    return frameId >= m_firstRetained && slot.m_frameId == frameId ? &slot : nullptr;
                }

                if (m_mode != ProfileRecordMode::LiveStatsOnly)
                    return nullptr;
                if (m_liveRecord.m_frameId == frameId)
                    return &m_liveRecord;
                auto& pending = LivePending(frameId);
                return pending.m_frameId == frameId ? &pending : nullptr;
            }

            void ChangeMode(ProfileRecordMode mode)
            {
                if (m_mode == mode)
                    return;

                // Mode遷移前に送ったLiveの描画・GPU提出を新しい計測に混ぜない
                for (auto& record : m_livePending)
                    record.m_frameId = 0;
                m_liveRecord.m_frameId = 0;
                m_firstLiveFrameId = m_lastLiveFrameId = m_liveGpuFrameId = 0;
                m_liveGpuWorkMs.reset();
                m_mode = mode;
            }
        };

        std::unique_ptr<ProfilerCore> g_core;
        thread_local ThreadContext* g_context = nullptr;

        ThreadContext* ActiveContext()
        {
            return g_context && g_context->m_activeFrameId != 0 ? g_context : nullptr;
        }

        void BeginFrame(ProfileThreadKind thread, std::uint64_t frameId, ProfileRecordMode mode)
        {
            if (frameId == 0 || mode == ProfileRecordMode::Off)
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
            context.m_mode = mode;
            context.m_activeFrameId = frameId;
            context.m_start = ProfileClock::now();
            context.m_breakdown.fill(0.0f);
            context.m_scopes.clear();
            context.m_currentScope = NO_PARENT_SCOPE;
            context.m_section = NO_BREAKDOWN_SECTION;
            context.m_renderStats.clear();
            context.m_currentStats = NO_RENDER_STATS;
            context.m_memory.reset();
            context.m_ecs.reset();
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
            auto* target = g_core->FindFrame(frameId, context->m_mode);
            if (!target)
                return;
            auto& record = *target;

            if (thread == ProfileThreadKind::Main)
            {
                StoreThread(*context, record.m_main, end);
                if (context->m_ecs)
                {
                    record.m_ecs = std::move(*context->m_ecs);
                    record.m_validFlags |= static_cast<std::uint8_t>(FrameValidFlags::Ecs);
                }
                record.m_validFlags |= static_cast<std::uint8_t>(FrameValidFlags::Main);
            }
            else
            {
                StoreThread(*context, record.m_render, end);
                StoreRenderStats(*context, record);
                if (context->m_memory)
                {
                    record.m_memory = *context->m_memory;
                    record.m_validFlags |= static_cast<std::uint8_t>(FrameValidFlags::Memory);
                }
                record.m_validFlags |= static_cast<std::uint8_t>(FrameValidFlags::Render);
            }

            // LiveはMainとRenderが揃った同一IDを公開し、次の予約に使えるバッファを戻す
            if (context->m_mode == ProfileRecordMode::LiveStatsOnly)
            {
                if (record.IsComplete() && frameId > g_core->m_liveRecord.m_frameId)
                {
                    std::swap(g_core->m_liveRecord, record);
                    record.m_frameId = 0;
                }
                return;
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
        g_core->ChangeMode(ProfileRecordMode::Off);
        ++g_core->m_revision;
        ++g_core->m_scopeRevision;
        ++g_core->m_session;
    }

    void Profiler::BeginMainFrame(std::uint64_t frameId, ProfileRecordMode mode)
    {
        if (!g_core)
            return;

        if (frameId == 0)
            mode = ProfileRecordMode::Off;

        {
            // Render側はMainが予約したIDとModeにのみ書き込める
            std::lock_guard lock(g_core->m_mutex);
            g_core->ChangeMode(mode);
            if (mode == ProfileRecordMode::LiveStatsOnly)
            {
                auto& live = g_core->LivePending(frameId);
                live.m_frameId = frameId;
                live.m_validFlags = 0;
                live.m_frameTimeMs = 0.0f;
                if (g_core->m_firstLiveFrameId == 0)
                    g_core->m_firstLiveFrameId = frameId;
                g_core->m_lastLiveFrameId = frameId;
            }
            else if (mode == ProfileRecordMode::FullHistory)
            {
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
        }
        BeginFrame(ProfileThreadKind::Main, frameId, mode);
    }

    void Profiler::EndMainFrame() { EndFrame(ProfileThreadKind::Main); }

    void Profiler::SetFrameInterval(std::uint64_t frameId, float seconds, ProfileRecordMode mode)
    {
        if (!g_core || frameId == 0)
            return;

        std::lock_guard lock(g_core->m_mutex);
        if (auto* record = g_core->FindFrame(frameId, mode))
        {
            record->m_frameTimeMs = seconds * 1000.0f;
            if (mode == ProfileRecordMode::FullHistory && record->IsComplete())
                ++g_core->m_revision;
        }
    }

    void Profiler::BeginRenderFrame(std::uint64_t frameId, ProfileRecordMode mode)
    {
        BeginFrame(ProfileThreadKind::Render, frameId, mode);
    }

    void Profiler::EndRenderFrame() { EndFrame(ProfileThreadKind::Render); }

    void Profiler::SubmitGpuFrame(std::uint64_t frameId, GpuFrameRecord gpu, ProfileRecordMode mode)
    {
        if (!g_core)
            return;

        // 遅延結果は、上書きやResetを経ても同じフレームが残っている場合だけ受理する
        std::lock_guard lock(g_core->m_mutex);
        if (mode == ProfileRecordMode::LiveStatsOnly)
        {
            // GPUの遅延分は同じLive区間の最新値を保持し、確定済みのCPUフレームより遅れても表示に使う
            if (g_core->m_mode != mode || frameId < g_core->m_firstLiveFrameId ||
                frameId > g_core->m_lastLiveFrameId || frameId <= g_core->m_liveGpuFrameId)
                return;

            g_core->m_liveGpuFrameId = frameId;
            g_core->m_liveGpuWorkMs = gpu.m_workMs;
            if (auto* record = g_core->FindFrame(frameId, mode))
            {
                gpu.m_scopes.clear();
                record->m_gpu = std::move(gpu);
                record->m_validFlags |= static_cast<std::uint8_t>(FrameValidFlags::Gpu);
            }
            return;
        }

        auto* record = g_core->FindFrame(frameId, mode);
        if (!record)
            return;
        record->m_gpu = std::move(gpu);
        record->m_validFlags |= static_cast<std::uint8_t>(FrameValidFlags::Gpu);
        if (record->IsComplete())
            ++g_core->m_revision;
        ++g_core->m_scopeRevision;
    }

    std::optional<LiveStats> Profiler::ReadLiveStats(std::uintptr_t targetKey)
    {
        if (!g_core)
            return std::nullopt;

        std::lock_guard lock(g_core->m_mutex);
        const auto mode = g_core->m_mode;
        if (mode == ProfileRecordMode::Off)
            return std::nullopt;

        // モード切替直後はLive初回のMain/Renderが揃うまで直近履歴を参照する
        const bool useLive = mode == ProfileRecordMode::LiveStatsOnly && g_core->m_liveRecord.m_frameId != 0;
        const auto* frame = useLive ? &g_core->m_liveRecord
            : g_core->FindFrame(g_core->m_newest, ProfileRecordMode::FullHistory);
        if (!frame)
            return std::nullopt;

        LiveStats stats;
        stats.m_frameId = frame->m_frameId;
        stats.m_mode = useLive ? mode : ProfileRecordMode::FullHistory;
        stats.m_frameTimeMs = frame->m_frameTimeMs;
        stats.m_mainWorkMs = frame->m_main.m_workMs;
        stats.m_renderWorkMs = frame->m_render.m_workMs;
        if (useLive)
            stats.m_gpuWorkMs = g_core->m_liveGpuWorkMs;
        else
        {
            for (auto id = frame->m_frameId; id >= g_core->m_oldest; --id)
            {
                const auto* previous = g_core->FindFrame(id, ProfileRecordMode::FullHistory);
                if (previous && previous->IsComplete() && previous->HasGpu())
                {
                    stats.m_gpuWorkMs = previous->m_gpu.m_workMs;
                    break;
                }
            }
        }
        if (frame->Has(FrameValidFlags::Memory))
            stats.m_memory = frame->m_memory;

        // Cameraの集計値に子の描画が含まれるため、LightShadowは別表示する件数だけを取り出す
        if (targetKey == 0)
            return stats;
        for (const auto& item : frame->m_renderStats)
        {
            if (item.m_kind == RenderStatsKind::Camera && item.m_targetKey == targetKey)
            {
                stats.m_hasView = true;
                Accumulate(stats.m_render, item.m_render);
                Accumulate(stats.m_culling, item.m_culling);
            }
            else if (item.m_kind == RenderStatsKind::LightShadow && item.m_parentIndex != NO_RENDER_STATS)
            {
                const auto& parent = frame->m_renderStats[item.m_parentIndex];
                if (parent.m_kind == RenderStatsKind::Camera && parent.m_targetKey == targetKey)
                    stats.m_shadowDrawCalls += item.m_render.m_drawCalls;
            }
        }
        return stats;
    }

    bool Profiler::IsRecordingRenderFrame()
    {
        const auto* context = ActiveContext();
        return context && context->m_thread == ProfileThreadKind::Render;
    }

    void Profiler::SampleProcessMemory(MemoryStats& stats)
    {
        PROCESS_MEMORY_COUNTERS_EX counters{};
        counters.cb = sizeof(counters);
        if (!K32GetProcessMemoryInfo(GetCurrentProcess(),
            reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof(counters)))
            counters = {};
        stats.m_ramWorkingSetBytes = counters.WorkingSetSize;
        stats.m_ramPrivateBytes = counters.PrivateUsage;
    }

    void Profiler::SubmitMemoryStats(const MemoryStats& stats)
    {
        if (IsRecordingRenderFrame())
            g_context->m_memory = stats;
    }

    bool Profiler::WantsEcsStats()
    {
        const auto* context = ActiveContext();
        return context && context->m_thread == ProfileThreadKind::Main &&
            context->m_mode == ProfileRecordMode::FullHistory && !context->m_ecs;
    }

    void Profiler::SubmitEcsStats(EcsStats stats)
    {
        if (WantsEcsStats())
            g_context->m_ecs = std::move(stats);
    }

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
        if (const auto* context = ActiveContext(); context && context->m_mode == ProfileRecordMode::FullHistory)
            Begin(name, ProfileClock::now(), context->m_section);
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
        if (context->m_mode == ProfileRecordMode::FullHistory)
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

    Profiler::RenderStatsScope::RenderStatsScope(std::string_view name, RenderStatsKind kind, std::uintptr_t targetKey)
    {
        auto* context = ActiveContext();
        if (!context || context->m_thread != ProfileThreadKind::Render)
            return;

        m_index = context->m_renderStats.size();
        const auto label = context->m_mode == ProfileRecordMode::FullHistory ? name : std::string_view{};
        context->m_renderStats.push_back({ std::string(label), kind, context->m_currentStats, targetKey });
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
