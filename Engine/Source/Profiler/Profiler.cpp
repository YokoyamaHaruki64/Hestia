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
        constexpr std::size_t WORKER_FLUSH_JOB_COUNT = 64;  // ワーカーが溜めたジョブをtry_lockで提出し始める件数（仮）

        // ワーカーが実行を終え、帰属先のフレームへの提出を待つジョブ
        struct PendingWorkerJob
        {
            std::uint64_t frameId = 0;
            std::size_t firstScope = 0;     // ThreadContext::scopes内の根のScopeの添字
            std::size_t scopeCount = 0;     // 根と子のScopeの数。Scopeを記録しない構成では0
            float busyMs = 0.0f;
            float queueWaitMs = 0.0f;
            std::uint32_t jobCount = 0;     // 根のジョブと、その中のHelpWaitで入れ子に実行したジョブの数
            bool stolen = false;
        };

        // 計測スレッドごとの記録中フレーム。登録後は所属スレッドだけが更新する
        struct ThreadContext
        {
            ProfileThreadKind thread{};
            std::uint32_t workerIndex = 0;  // Workerだけが使うFrameRecord::workersの添字
            ProfileRecordMode mode = ProfileRecordMode::Off;
            std::uint64_t activeFrameId = 0;    // 0は記録中のフレームなし
            ProfileClock::time_point start;
            // Main・Renderで共用するため要素数の多いRender側に合わせる。単位はms
            std::array<float, static_cast<std::size_t>(RenderBreakdownCategory::Count)> breakdown{};
            std::vector<ScopeEvent> scopes;
            std::uint16_t currentScope = NO_PARENT_SCOPE;   // 開いている最内のscopes添字
            std::uint8_t section = NO_BREAKDOWN_SECTION;    // 計測中のBreakdown区間
            std::vector<RenderStats> renderStats;
            std::size_t currentStats = NO_RENDER_STATS;     // 開いている最内のrenderStats添字
            RenderPassTimes passTimes{};                    // Render：描画パスの段階ごとの時間
            std::optional<MemoryStats> memory;              // Render Frameでだけ提出する
            std::optional<EcsStats> ecs;                    // Main FrameのFullHistoryでだけ提出する
            float jobWaitMs = 0.0f;                         // Main：Waitの時間と、HelpWaitでジョブを実行していなかった時間
            double helpJobMs = 0.0;                         // Main：実行したジョブの時間の累計。HelpWaitの待ち時間から引く
            std::uint32_t jobCount = 0;                     // Main：実行したジョブの数
            std::uint32_t currentJobCount = 0;              // Worker：開いている根のジョブと入れ子のジョブの数
            std::vector<PendingWorkerJob> pendingJobs;      // Worker：提出待ちのジョブ。Scopeはscopesに続けて溜める
        };

        // 全スレッドの記録と履歴を所有し、mutexで提出と参照を排他する
        struct ProfilerCore
        {
            std::mutex mutex;
            std::vector<std::unique_ptr<ThreadContext>> threads;    // 各スレッドのg_contextの所有者
            std::unordered_set<std::string> scopeNames;             // RegisterScopeNameで返す文字列の所有者
            std::array<FrameRecord, HISTORY_SIZE> history;          // frameIdを剰余で割り当てるリング

            // 描画の2枠と準備中のMain Frameを受け、確定した最新の1枠だけを公開する
            std::array<FrameRecord, 3> livePending;
            FrameRecord liveRecord;
            ProfileRecordMode mode = ProfileRecordMode::Off;
            std::uint64_t firstLiveFrameId = 0;     // 現在のLive区間で予約した最初と最後のID
            std::uint64_t lastLiveFrameId = 0;
            std::uint64_t liveGpuFrameId = 0;       // liveGpuWorkMsを提出したID。古いGPU結果を拒否する
            std::optional<float> liveGpuWorkMs;
            std::uint64_t firstRetained = 1;        // historyに残る最古のID
            std::uint64_t oldest = 0;               // Main・Render完了済みの公開範囲。0は空
            std::uint64_t newest = 0;
            std::uint64_t revision = 0;             // 完了済みフレームの公開内容が変わるたびに進める
            std::uint64_t scopeRevision = 0;        // 提出済みScopeが増減するたびに進める
            std::uint64_t session = 0;              // Resetのたびに進める
            JobSystemInfo jobSystem;                // 予約するフレームのworkersの要素数に使う

            // FullHistoryでframeIdが入る履歴スロット
            FrameRecord& Slot(std::uint64_t frameId) { return history[frameId % HISTORY_SIZE]; }

            // LiveStatsOnlyでframeIdが入る準備中スロット
            FrameRecord& LivePending(std::uint64_t frameId) { return livePending[frameId % livePending.size()]; }

            // Modeに応じた保存先から、同じIDが残っているレコードを探す
            FrameRecord* FindFrame(std::uint64_t frameId, ProfileRecordMode mode)
            {
                if (frameId == 0 || mode == ProfileRecordMode::Off)
                    return nullptr;
                if (mode == ProfileRecordMode::FullHistory)
                {
                    auto& slot = Slot(frameId);
                    return frameId >= firstRetained && slot.frameId == frameId ? &slot : nullptr;
                }

                if (mode != ProfileRecordMode::LiveStatsOnly)
                    return nullptr;
                if (liveRecord.frameId == frameId)
                    return &liveRecord;
                auto& pending = LivePending(frameId);
                return pending.frameId == frameId ? &pending : nullptr;
            }

            // Mode変更時にLiveの準備中・公開中レコードを破棄する
            void ChangeMode(ProfileRecordMode mode)
            {
                if (this->mode == mode)
                    return;

                // Mode遷移前に送ったLiveの描画・GPU提出を新しい計測に混ぜない
                for (auto& record : livePending)
                    record.frameId = 0;
                liveRecord.frameId = 0;
                firstLiveFrameId = lastLiveFrameId = liveGpuFrameId = 0;
                liveGpuWorkMs.reset();
                this->mode = mode;
            }
        };

        std::unique_ptr<ProfilerCore> g_core;
        thread_local ThreadContext* g_context = nullptr;    // 非所有。g_core->threadsが所有する

        // 現在のスレッドがフレームを記録中ならそのContextを返す
        ThreadContext* ActiveContext()
        {
            return g_context && g_context->activeFrameId != 0 ? g_context : nullptr;
        }

        // スレッドのContextを初回に登録し、フレームの記録状態を初期化する
        void BeginFrame(ProfileThreadKind thread, std::uint64_t frameId, ProfileRecordMode mode)
        {
            if (frameId == 0 || mode == ProfileRecordMode::Off)
            {
                if (g_context)
                    g_context->activeFrameId = 0;
                return;
            }
            if (!g_core)
                return;

            // 登録後の記録バッファは所属スレッドだけが更新する
            if (!g_context)
            {
                std::lock_guard lock(g_core->mutex);
                auto context = std::make_unique<ThreadContext>();
                g_context = context.get();
                g_core->threads.push_back(std::move(context));
            }

            // 前フレームの集計を捨て、このフレームの記録を始める
            auto& context = *g_context;
            context.thread = thread;
            context.mode = mode;
            context.activeFrameId = frameId;
            context.start = ProfileClock::now();
            context.breakdown.fill(0.0f);
            context.scopes.clear();
            context.currentScope = NO_PARENT_SCOPE;
            context.section = NO_BREAKDOWN_SECTION;
            context.renderStats.clear();
            context.currentStats = NO_RENDER_STATS;
            context.passTimes.fill(0.0f);
            context.memory.reset();
            context.ecs.reset();
            context.jobWaitMs = 0.0f;
            context.helpJobMs = 0.0;
            context.jobCount = 0;
        }

        // スレッドの集計をフレームレコードへ移す
        template<class Category>
        void StoreThread(ThreadContext& context, ThreadFrameRecord<Category>& target, ProfileClock::time_point end)
        {
            // 排他区間と実測時間の差をOthersとし、末尾の待機区間をCPU処理時間から除く
            target.start = context.start;
            target.end = end;
            target.totalMs = std::chrono::duration<float, std::milli>(end - context.start).count();
            std::copy_n(context.breakdown.begin(), target.breakdown.size(), target.breakdown.begin());
            const float sum = std::accumulate(target.breakdown.begin(), target.breakdown.end(), 0.0f);
            target.breakdown[static_cast<std::size_t>(Category::Others)] = std::max(0.0f, target.totalMs - sum);
            target.workMs = std::max(0.0f, target.totalMs - target.breakdown.back());
            target.scopes.swap(context.scopes);
        }

        // 描画件数を合計へ加える
        void Accumulate(RenderCounters& total, const RenderCounters& counters)
        {
            total.drawCalls += counters.drawCalls;
            total.batches += counters.batches;
            total.instances += counters.instances;
            total.triangles += counters.triangles;
            total.vertices += counters.vertices;
        }

        // カリング件数を合計へ加える
        void Accumulate(CullingCounters& total, const CullingCounters& counters)
        {
            total.staticCandidates += counters.staticCandidates;
            total.staticVisible += counters.staticVisible;
            total.dynamicCandidates += counters.dynamicCandidates;
            total.dynamicVisible += counters.dynamicVisible;
        }

        // 描画統計の項目をレコードへ移し、フレーム合計と親子の合計を作る
        void StoreRenderStats(ThreadContext& context, FrameRecord& record)
        {
            record.renderStats.swap(context.renderStats);
            record.renderTotal = {};
            record.cullingTotal = {};

            // 直接値を一度だけ合計し、逆順で子の合計を親へ伝播する
            for (const auto& stats : record.renderStats)
            {
                Accumulate(record.renderTotal, stats.render);
                Accumulate(record.cullingTotal, stats.culling);
            }
            for (auto i = record.renderStats.size(); i > 0; --i)
            {
                const auto& stats = record.renderStats[i - 1];
                if (stats.parentIndex == NO_RENDER_STATS)
                    continue;
                auto& parent = record.renderStats[stats.parentIndex];
                Accumulate(parent.render, stats.render);
                Accumulate(parent.culling, stats.culling);
            }
        }

        // スレッドの集計を予約済みレコードへ提出し、完成したフレームを公開する
        void EndFrame(ProfileThreadKind thread)
        {
            auto* context = ActiveContext();
            if (!context || context->thread != thread)
                return;

            // 記録を閉じてから、上書き・Reset後も同じIDが残っている場合だけ提出する
            const auto end = ProfileClock::now();
            const auto frameId = std::exchange(context->activeFrameId, 0);
            std::lock_guard lock(g_core->mutex);
            auto* target = g_core->FindFrame(frameId, context->mode);
            if (!target)
                return;
            auto& record = *target;

            // スレッドごとの集計と付随する統計を移し、提出済みビットを立てる
            if (thread == ProfileThreadKind::Main)
            {
                StoreThread(*context, record.main, end);
                if (context->ecs)
                {
                    record.ecs = std::move(*context->ecs);
                    record.validFlags |= static_cast<std::uint8_t>(FrameValidFlags::Ecs);
                }

                // ワーカーが先に足したジョブ数へ、Mainが実行した分を加える
                record.jobs.mainJobWaitMs = context->jobWaitMs;
                record.jobs.jobCount += context->jobCount;
                record.validFlags |= static_cast<std::uint8_t>(FrameValidFlags::Main);
            }
            else
            {
                StoreThread(*context, record.render, end);
                StoreRenderStats(*context, record);
                record.renderPasses = context->passTimes;
                if (context->memory)
                {
                    record.memory = *context->memory;
                    record.validFlags |= static_cast<std::uint8_t>(FrameValidFlags::Memory);
                }
                record.validFlags |= static_cast<std::uint8_t>(FrameValidFlags::Render);
            }

            // LiveはMainとRenderが揃った同一IDを公開し、次の予約に使えるバッファを戻す
            if (context->mode == ProfileRecordMode::LiveStatsOnly)
            {
                if (record.IsComplete() && frameId > g_core->liveRecord.frameId)
                {
                    std::swap(g_core->liveRecord, record);
                    record.frameId = 0;
                }
                return;
            }

            // Timelineは片方のスレッドが提出した時点で参照できる
            ++g_core->scopeRevision;

            // 遅れて完成したフレームも同じIDのスロットへ公開する
            if (record.IsComplete())
            {
                if (g_core->oldest == 0 || frameId < g_core->oldest)
                    g_core->oldest = frameId;
                g_core->newest = std::max(g_core->newest, frameId);
                ++g_core->revision;
            }
        }

        // Breakdown区間のScope表示名。各Categoryの並びと一致させる
        constexpr const char* MAIN_NAMES[] = { "Fixed Update", "ECS", "Script",
            "Editor UI", "Frame End", "Others", "Render Wait" };
        constexpr const char* RENDER_NAMES[] = { "Frame Setup", "Own Pass", "Submit",
            "Overlay Render", "Others", "Pass Wait", "GPU Wait" };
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
        // thread_localのため外せるのは呼び出しスレッドの参照だけ。他の計測スレッドは停止済みが前提
        g_context = nullptr;
        g_core.reset();
    }

    void Profiler::Reset()
    {
        if (!g_core)
            return;

        // 履歴を無効化し、各世代を進めて参照側に再取得させる
        std::lock_guard lock(g_core->mutex);
        for (auto& record : g_core->history)
            record.frameId = 0;
        g_core->oldest = 0;
        g_core->newest = 0;
        g_core->ChangeMode(ProfileRecordMode::Off);
        ++g_core->revision;
        ++g_core->scopeRevision;
        ++g_core->session;
    }

    void Profiler::BeginMainFrame(std::uint64_t frameId, ProfileRecordMode mode)
    {
        if (!g_core)
            return;

        if (frameId == 0)
            mode = ProfileRecordMode::Off;

        {
            // Render側はMainが予約したIDとModeにのみ書き込める
            std::lock_guard lock(g_core->mutex);
            g_core->ChangeMode(mode);
            if (mode == ProfileRecordMode::LiveStatsOnly)
            {
                auto& live = g_core->LivePending(frameId);
                live.frameId = frameId;
                live.validFlags = 0;
                live.frameTimeMs = 0.0f;
                if (g_core->firstLiveFrameId == 0)
                    g_core->firstLiveFrameId = frameId;
                g_core->lastLiveFrameId = frameId;
            }
            else if (mode == ProfileRecordMode::FullHistory)
            {
                // 履歴スロットを予約し、上書きで押し出された範囲を保持範囲から外す
                auto& record = g_core->Slot(frameId);
                record.frameId = frameId;
                record.validFlags = 0;
                record.frameTimeMs = 0.0f;

                // ワーカーは提出済みのビットを持たず追記するため、予約時に前の内容を消しておく
                record.workers.resize(g_core->jobSystem.workerCount);
                for (auto& worker : record.workers)
                {
                    worker.scopes.clear();
                    worker.jobs.clear();
                    worker.busyMs = 0.0f;
                }
                record.jobs = {};

                const auto firstRetained = frameId >= HISTORY_SIZE ? frameId - HISTORY_SIZE + 1 : 1;
                if (firstRetained > g_core->firstRetained)
                    ++g_core->scopeRevision;
                g_core->firstRetained = firstRetained;

                // 範囲が進んだ場合は公開済みの先頭を次の有効なレコードへ移す
                if (g_core->oldest != 0 && g_core->oldest < g_core->firstRetained)
                {
                    auto first = g_core->firstRetained;
                    while (first <= g_core->newest &&
                        (g_core->Slot(first).frameId != first || !g_core->Slot(first).IsComplete()))
                        ++first;
                    if (first > g_core->newest)
                        g_core->oldest = g_core->newest = 0;
                    else
                        g_core->oldest = first;
                    ++g_core->revision;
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

        std::lock_guard lock(g_core->mutex);
        if (auto* record = g_core->FindFrame(frameId, mode))
        {
            record->frameTimeMs = seconds * 1000.0f;
            if (mode == ProfileRecordMode::FullHistory && record->IsComplete())
                ++g_core->revision;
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
        std::lock_guard lock(g_core->mutex);
        if (mode == ProfileRecordMode::LiveStatsOnly)
        {
            // GPUの遅延分は同じLive区間の最新値を保持し、確定済みのCPUフレームより遅れても表示に使う
            if (g_core->mode != mode || frameId < g_core->firstLiveFrameId ||
                frameId > g_core->lastLiveFrameId || frameId <= g_core->liveGpuFrameId)
                return;

            g_core->liveGpuFrameId = frameId;
            g_core->liveGpuWorkMs = gpu.workMs;
            if (auto* record = g_core->FindFrame(frameId, mode))
            {
                gpu.scopes.clear();
                record->gpu = std::move(gpu);
                record->validFlags |= static_cast<std::uint8_t>(FrameValidFlags::Gpu);
            }
            return;
        }

        auto* record = g_core->FindFrame(frameId, mode);
        if (!record)
            return;
        record->gpu = std::move(gpu);
        record->validFlags |= static_cast<std::uint8_t>(FrameValidFlags::Gpu);
        if (record->IsComplete())
            ++g_core->revision;
        ++g_core->scopeRevision;
    }

    std::optional<LiveStats> Profiler::ReadLiveStats(std::uintptr_t targetKey)
    {
        if (!g_core)
            return std::nullopt;

        std::lock_guard lock(g_core->mutex);
        const auto mode = g_core->mode;
        if (mode == ProfileRecordMode::Off)
            return std::nullopt;

        // モード切替直後はLive初回のMain/Renderが揃うまで直近履歴を参照する
        const bool useLive = mode == ProfileRecordMode::LiveStatsOnly && g_core->liveRecord.frameId != 0;
        const auto* frame = useLive ? &g_core->liveRecord
            : g_core->FindFrame(g_core->newest, ProfileRecordMode::FullHistory);
        if (!frame)
            return std::nullopt;

        LiveStats stats;
        stats.frameId = frame->frameId;
        stats.mode = useLive ? mode : ProfileRecordMode::FullHistory;
        stats.frameTimeMs = frame->frameTimeMs;
        stats.mainWorkMs = frame->main.workMs;
        stats.renderWorkMs = frame->render.workMs;
        // GPU結果は遅れて届くため、履歴ではGPU提出済みの直近フレームまで遡る
        if (useLive)
            stats.gpuWorkMs = g_core->liveGpuWorkMs;
        else
        {
            for (auto id = frame->frameId; id >= g_core->oldest; --id)
            {
                const auto* previous = g_core->FindFrame(id, ProfileRecordMode::FullHistory);
                if (previous && previous->IsComplete() && previous->HasGpu())
                {
                    stats.gpuWorkMs = previous->gpu.workMs;
                    break;
                }
            }
        }
        if (frame->Has(FrameValidFlags::Memory))
            stats.memory = frame->memory;

        // Cameraの集計値に子の描画が含まれるため、LightShadowは別表示する件数だけを取り出す
        if (targetKey == 0)
            return stats;
        for (const auto& item : frame->renderStats)
        {
            if (item.kind == RenderStatsKind::Camera && item.targetKey == targetKey)
            {
                stats.hasView = true;
                Accumulate(stats.render, item.render);
                Accumulate(stats.culling, item.culling);
            }
            else if (item.kind == RenderStatsKind::LightShadow && item.parentIndex != NO_RENDER_STATS)
            {
                const auto& parent = frame->renderStats[item.parentIndex];
                if (parent.kind == RenderStatsKind::Camera && parent.targetKey == targetKey)
                    stats.shadowDrawCalls += item.render.drawCalls;
            }
        }
        return stats;
    }

    bool Profiler::IsRecordingRenderFrame()
    {
        const auto* context = ActiveContext();
        return context && context->thread == ProfileThreadKind::Render;
    }

    void Profiler::SampleProcessMemory(MemoryStats& stats)
    {
        PROCESS_MEMORY_COUNTERS_EX counters{};
        counters.cb = sizeof(counters);
        if (!K32GetProcessMemoryInfo(GetCurrentProcess(),
            reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof(counters)))
            counters = {};
        stats.ramWorkingSetBytes = counters.WorkingSetSize;
        stats.ramPrivateBytes = counters.PrivateUsage;
    }

    void Profiler::SubmitMemoryStats(const MemoryStats& stats)
    {
        if (IsRecordingRenderFrame())
            g_context->memory = stats;
    }

    bool Profiler::WantsEcsStats()
    {
        const auto* context = ActiveContext();
        return context && context->thread == ProfileThreadKind::Main &&
            context->mode == ProfileRecordMode::FullHistory && !context->ecs;
    }

    void Profiler::SubmitEcsStats(EcsStats stats)
    {
        if (WantsEcsStats())
            g_context->ecs = std::move(stats);
    }

    const char* Profiler::RegisterScopeName(std::string_view name)
    {
        if (!g_core || name.empty())
            return "ECS Process";

        std::lock_guard lock(g_core->mutex);
        return g_core->scopeNames.emplace(name).first->c_str();
    }

    void Profiler::SetJobSystemInfo(const JobSystemInfo& info)
    {
        if (!g_core)
            return;

        std::lock_guard lock(g_core->mutex);
        g_core->jobSystem = info;
    }

    ProfileFrameRef Profiler::GetCurrentFrame()
    {
        // ワーカーではジョブの実行中だけ帰属先のフレームを開いているため、子ジョブは親のフレームを引き継ぐ
        const auto* context = ActiveContext();
        if (!context || context->mode != ProfileRecordMode::FullHistory)
            return {};
        return { context->activeFrameId, context->mode };
    }

    void Profiler::BeginWorkerThread(std::uint32_t workerIndex)
    {
        if (!g_core)
            return;

        // フレームの開始・終了を持たないため、BeginFrameを通さずに登録する
        std::lock_guard lock(g_core->mutex);
        auto context = std::make_unique<ThreadContext>();
        context->thread = ProfileThreadKind::Worker;
        context->workerIndex = workerIndex;
        g_context = context.get();
        g_core->threads.push_back(std::move(context));
    }

    void Profiler::FlushWorker(bool wait)
    {
        if (!g_core || !g_context || g_context->thread != ProfileThreadKind::Worker || g_context->pendingJobs.empty())
            return;

        // UIのReadHistoryがロックを持っている間、実行中のワーカーを止めないよう、待たない提出は諦めて溜め続ける
        auto& context = *g_context;
        std::unique_lock lock(g_core->mutex, std::defer_lock);
        if (wait)
            lock.lock();
        else if (!lock.try_lock())
            return;

        for (const auto& job : context.pendingJobs)
        {
            // 上書き・Reset済みのフレームに帰属するジョブは捨てる
            auto* record = g_core->FindFrame(job.frameId, ProfileRecordMode::FullHistory);
            if (!record || context.workerIndex >= record->workers.size())
                continue;
            auto& worker = record->workers[context.workerIndex];
            const auto base = worker.scopes.size();
            if (base + job.scopeCount >= NO_PARENT_SCOPE)
                continue;

            // 親の添字を、ワーカーの溜め先からフレームの配列での位置へ付け替えて追記する
            for (std::size_t i = 0; i < job.scopeCount; ++i)
            {
                auto event = context.scopes[job.firstScope + i];
                if (event.parentIndex != NO_PARENT_SCOPE)
                    event.parentIndex = static_cast<std::uint16_t>(event.parentIndex - job.firstScope + base);
                worker.scopes.push_back(event);
            }
            if (job.scopeCount != 0)
                worker.jobs.push_back({ static_cast<std::uint16_t>(base), job.queueWaitMs, job.stolen });
            worker.busyMs += job.busyMs;
            record->jobs.jobCount += job.jobCount;
        }

        // 後から届いた分もTimelineとグラフのキャッシュに反映させる
        ++g_core->scopeRevision;
        ++g_core->revision;
        context.pendingJobs.clear();
        context.scopes.clear();
        context.currentScope = NO_PARENT_SCOPE;
    }

    Profiler::ReadHistory::ReadHistory()
    {
        if (g_core)
            m_lock = std::unique_lock(g_core->mutex);
    }

    const FrameRecord* Profiler::ReadHistory::Find(std::uint64_t frameId) const
    {
        if (!m_lock || frameId < g_core->firstRetained)
            return nullptr;
        const auto& record = g_core->Slot(frameId);
        return record.frameId == frameId && record.IsComplete() ? &record : nullptr;
    }

    void Profiler::ReadHistory::ForEachSubmittedFrame(const std::function<void(const FrameRecord&)>& visit) const
    {
        if (!m_lock)
            return;

        // 保持範囲外や、予約しただけで未提出のスロットは除外する
        for (const auto& record : g_core->history)
        {
            if (record.frameId >= g_core->firstRetained && record.validFlags != 0)
                visit(record);
        }
    }

    std::uint64_t Profiler::ReadHistory::GetScopeRevision() const { return m_lock ? g_core->scopeRevision : 0; }

    JobSystemInfo Profiler::ReadHistory::GetJobSystemInfo() const { return m_lock ? g_core->jobSystem : JobSystemInfo{}; }

    std::uint64_t Profiler::ReadHistory::GetOldestFrameId() const { return m_lock ? g_core->oldest : 0; }
    std::uint64_t Profiler::ReadHistory::GetNewestFrameId() const { return m_lock ? g_core->newest : 0; }
    std::uint64_t Profiler::ReadHistory::GetRevision() const { return m_lock ? g_core->revision : 0; }
    std::uint64_t Profiler::ReadHistory::GetSession() const { return m_lock ? g_core->session : 0; }

    Profiler::Scope::Scope(const char* name)
    {
        if (const auto* context = ActiveContext(); context && context->mode == ProfileRecordMode::FullHistory)
            Begin(name, ProfileClock::now(), context->section);
    }

    Profiler::Scope::~Scope()
    {
        if (m_index != NO_PARENT_SCOPE)
            End(ProfileClock::now());
    }

    void Profiler::Scope::Begin(const char* name, ProfileClock::time_point start, std::uint8_t section)
    {
        auto& context = *g_context;
        if (context.scopes.size() >= NO_PARENT_SCOPE)
            return;

        // 親と開いている区間を添字で保持し、配列の再確保後も参照できるようにする
        const auto parent = context.currentScope;
        const auto depth = parent == NO_PARENT_SCOPE ? 0 : context.scopes[parent].depth + 1;
        m_index = static_cast<std::uint16_t>(context.scopes.size());
        context.scopes.push_back({ name, start, start, parent, static_cast<std::uint16_t>(depth), section });
        context.currentScope = m_index;
    }

    void Profiler::Scope::End(ProfileClock::time_point end)
    {
        if (m_index == NO_PARENT_SCOPE)
            return;
        auto& event = g_context->scopes[m_index];
        event.end = end;
        g_context->currentScope = event.parentIndex;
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
        if (!context || context->thread != thread)
            return;

        assert(context->section == NO_BREAKDOWN_SECTION);
        m_section = section;
        g_context->section = section;
        m_start = ProfileClock::now();
#if HESTIA_PROFILE_SCOPES
        if (context->mode == ProfileRecordMode::FullHistory)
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
        g_context->breakdown[m_section] += std::chrono::duration<float, std::milli>(end - m_start).count();
        g_context->section = NO_BREAKDOWN_SECTION;
    }

    Profiler::JobScope::JobScope(const char* name, ProfileFrameRef frame, ProfileClock::time_point enqueueTime, bool stolen)
    {
        auto* context = g_context;
        if (!context)
            return;
        name = name ? name : "Job";

        if (context->thread == ProfileThreadKind::Worker)
        {
            if (context->activeFrameId == 0)
            {
                // 帰属先がFullHistoryのフレームでなければ、子のScopeも含めて記録しない
                if (frame.frameId == 0 || frame.mode != ProfileRecordMode::FullHistory)
                    return;

                // 実行中だけ帰属先のフレームを開き、ジョブ内のHE_PROFILE_SCOPEを子として記録させる
                context->activeFrameId = frame.frameId;
                context->mode = frame.mode;
                context->currentScope = NO_PARENT_SCOPE;
                context->currentJobCount = 0;
                m_outermost = true;
                m_firstScope = context->scopes.size();
                m_start = ProfileClock::now();
                m_queueWaitMs = std::chrono::duration<float, std::milli>(m_start - enqueueTime).count();
                m_stolen = stolen;
            }
            else
                m_start = ProfileClock::now();

            // HelpWaitの中で入れ子に実行したジョブは、一番外側のジョブのフレームに子として記録する
            ++context->currentJobCount;
            m_active = true;
#if HESTIA_PROFILE_SCOPES
            m_scope.Begin(name, m_start, NO_BREAKDOWN_SECTION);
#endif
            return;
        }

        // Main・Renderでは、記録中のフレームに通常のScopeとして記録する
        if (context->activeFrameId == 0 || context->mode != ProfileRecordMode::FullHistory)
            return;
        m_active = true;
        m_start = ProfileClock::now();
#if HESTIA_PROFILE_SCOPES
        m_scope.Begin(name, m_start, context->section);
#endif
    }

    Profiler::JobScope::~JobScope()
    {
        if (!m_active)
            return;

        const auto end = ProfileClock::now();
        m_scope.End(end);
        auto& context = *g_context;
        const auto elapsedMs = std::chrono::duration<float, std::milli>(end - m_start).count();

        // MainはHelpWaitの中で実行したジョブの時間を、待ち時間から引けるよう累計する
        if (context.thread != ProfileThreadKind::Worker)
        {
            if (context.thread == ProfileThreadKind::Main)
            {
                context.helpJobMs += elapsedMs;
                ++context.jobCount;
            }
            return;
        }
        if (!m_outermost)
            return;

        // 帰属先のフレームを閉じて提出待ちへ移し、溜まったら実行を止めない範囲で提出する
        context.pendingJobs.push_back({ context.activeFrameId, m_firstScope, context.scopes.size() - m_firstScope,
            elapsedMs, m_queueWaitMs, context.currentJobCount, m_stolen });
        context.activeFrameId = 0;
        if (context.pendingJobs.size() >= WORKER_FLUSH_JOB_COUNT)
            FlushWorker(false);
    }

    Profiler::JobWaitScope::JobWaitScope(bool help)
    {
        const auto* context = ActiveContext();
        if (!context || context->mode != ProfileRecordMode::FullHistory)
            return;

        m_active = true;
        m_start = ProfileClock::now();
        m_helpJobMs = context->helpJobMs;
#if HESTIA_PROFILE_SCOPES
        m_scope.Begin(help ? "Job HelpWait" : "Job Wait", m_start, context->section);
#else
        (void)help;
#endif
    }

    Profiler::JobWaitScope::~JobWaitScope()
    {
        if (!m_active)
            return;

        const auto end = ProfileClock::now();
        m_scope.End(end);

        // Mainだけ、待っていた時間からHelpWaitの中でジョブを実行した時間を除いて足す
        auto& context = *g_context;
        if (context.thread != ProfileThreadKind::Main)
            return;
        const double elapsedMs = std::chrono::duration<double, std::milli>(end - m_start).count();
        context.jobWaitMs += static_cast<float>(std::max(0.0, elapsedMs - (context.helpJobMs - m_helpJobMs)));
    }

    Profiler::RenderStatsScope::RenderStatsScope(std::string_view name, RenderStatsKind kind, std::uintptr_t targetKey)
    {
        auto* context = ActiveContext();
        if (!context || context->thread != ProfileThreadKind::Render)
            return;

        m_index = context->renderStats.size();
        const auto label = context->mode == ProfileRecordMode::FullHistory ? name : std::string_view{};
        context->renderStats.push_back({ std::string(label), kind, context->currentStats, targetKey });
        context->currentStats = m_index;
    }

    Profiler::RenderStatsScope::~RenderStatsScope()
    {
        if (m_index != NO_RENDER_STATS)
            g_context->currentStats = g_context->renderStats[m_index].parentIndex;
    }

    bool Profiler::IsRecordingRenderStats()
    {
        const auto* context = ActiveContext();
        return context && context->currentStats != NO_RENDER_STATS;
    }

    void Profiler::SubmitRenderCounters(const RenderCounters& counters)
    {
        auto* context = ActiveContext();
        if (context && context->currentStats != NO_RENDER_STATS)
            Accumulate(context->renderStats[context->currentStats].render, counters);
    }

    void Profiler::SubmitCullingCounters(const CullingCounters& counters)
    {
        auto* context = ActiveContext();
        if (context && context->currentStats != NO_RENDER_STATS)
            Accumulate(context->renderStats[context->currentStats].culling, counters);
    }

    void Profiler::SubmitRenderPassTimes(const RenderPassTimes& times)
    {
        auto* context = ActiveContext();
        if (!context || context->thread != ProfileThreadKind::Render)
            return;

        for (std::size_t stage = 0; stage < times.size(); ++stage)
            context->passTimes[stage] += times[stage];
    }
}
#endif
