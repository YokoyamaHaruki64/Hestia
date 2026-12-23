/*=============================================================================

 File   : JobSystem.cpp
 Desc   : ワーカーの起動と停止、キューの登録と取得、完了の公開と待機を実装する

------------------------------------------------------------------------------

 Date   : 2026/12/21
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Job/JobSystem.h"

#include <bit>

#include "Log/Logger.h"

namespace Hestia
{
    JobSystem* JobSystem::s_instance = nullptr;

    namespace
    {
        constexpr std::uint32_t NO_WORKER = std::numeric_limits<std::uint32_t>::max();

        thread_local std::uint32_t t_workerIndex = NO_WORKER;  // ワーカーなら自分のキューの番号
        thread_local std::uint32_t t_executingSlot = NO_WORKER; // 実行中のジョブの登録。HelpWaitの自己待ちの検出に使う
        thread_local std::uint32_t t_executingGeneration = 0;

        // 世代と残数を1語にまとめる
        constexpr std::uint64_t MakeState(std::uint32_t generation, std::uint32_t remaining) noexcept
        {
            return static_cast<std::uint64_t>(generation) << 32 | remaining;
        }

        // 状態の語から世代を取り出す
        constexpr std::uint32_t GetGeneration(std::uint64_t state) noexcept
        {
            return static_cast<std::uint32_t>(state >> 32);
        }

        // 状態の語から残数を取り出す
        constexpr std::uint32_t GetRemaining(std::uint64_t state) noexcept
        {
            return static_cast<std::uint32_t>(state);
        }

        // 世代が違えば再利用済み、残数が0なら完了。どちらもhandleの登録は終わっている
        constexpr bool IsDoneState(std::uint64_t state, std::uint32_t generation) noexcept
        {
            return GetGeneration(state) != generation || GetRemaining(state) == 0;
        }

        struct CoreCounts
        {
            std::uint32_t physical = 0;
            std::uint32_t logical = 0;
        };

        // 物理コア数と論理コア数を数える
        CoreCounts CountCores()
        {
            // 必要なバッファの大きさを問い合わせてから取得する
            DWORD length = 0;
            GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &length);
            std::vector<std::byte> buffer(length);
            auto* first = reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buffer.data());
            if (length == 0 || !GetLogicalProcessorInformationEx(RelationProcessorCore, first, &length))
                Logger::Fatal("Could not query the processor cores (Win32 " + std::to_string(GetLastError()) + ")");

            // 要素は可変長のため、各要素のSizeで次へ進む。論理コアは各コアの所属マスクのビット数
            CoreCounts counts;
            for (DWORD offset = 0; offset < length;)
            {
                const auto& info = *reinterpret_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buffer.data() + offset);
                ++counts.physical;
                for (WORD group = 0; group < info.Processor.GroupCount; ++group)
                    counts.logical += static_cast<std::uint32_t>(std::popcount(static_cast<std::uint64_t>(info.Processor.GroupMask[group].Mask)));
                offset += info.Size;
            }
            return counts;
        }
    }

    bool JobHandle::IsDone() const noexcept
    {
        if (m_slot == JobSystem::INVALID_INDEX)
            return true;

        assert(JobSystem::s_instance);
        const auto state = JobSystem::s_instance->m_slots[m_slot].state.load(std::memory_order_acquire);
        return IsDoneState(state, m_generation);
    }

    void JobHandle::Wait() const
    {
        // ワーカーが眠ると、キューに残ったジョブを実行する者がいなくなりデッドロックする
        assert(t_workerIndex == NO_WORKER);
        if (m_slot == JobSystem::INVALID_INDEX)
            return;

        // 待たずに済む場合は、待ち時間として記録しない
        assert(JobSystem::s_instance);
        if (IsDone())
            return;
#if HESTIA_PROFILER_ENABLED
        const Profiler::JobWaitScope profile(false);
#endif

        // 値の比較と眠る処理はatomic::waitが不可分に行うため、完了の通知を取りこぼさない
        auto& state = JobSystem::s_instance->m_slots[m_slot].state;
        for (;;)
        {
            const auto value = state.load(std::memory_order_acquire);
            if (IsDoneState(value, m_generation))
                return;
            state.wait(value, std::memory_order_acquire);
        }
    }

    void JobHandle::HelpWait() const
    {
        if (m_slot == JobSystem::INVALID_INDEX)
            return;

        // 自分が属する登録を待つと、自分の分の残数が減らず終わらない
        assert(m_slot != t_executingSlot || m_generation != t_executingGeneration);
        assert(JobSystem::s_instance);
        if (IsDone())
            return;
#if HESTIA_PROFILER_ENABLED
        const Profiler::JobWaitScope profile(true);
#endif
        JobSystem::s_instance->HelpUntil(*this);
    }

    JobSystem::~JobSystem()
    {
        Finalize();
    }

    void JobSystem::Initialize(const JobSystemConfig& config)
    {
        assert(s_instance == nullptr && m_workers.empty());
        assert(config.slotCapacity > 0 && config.queueCapacity > 0);

        // ワーカー数を決める。自動ではMainとRenderの分を物理コア数から引く
        const auto cores = CountCores();
        m_workerCount = config.workerCount != 0 ? config.workerCount : (cores.physical > 2 ? cores.physical - 2 : 1);
        m_slotCapacity = config.slotCapacity;
        m_queueCapacity = config.queueCapacity;

        // スロットを確保し、空きリストを先頭から順につなぐ
        m_slots = std::make_unique<JobSlot[]>(m_slotCapacity);
        for (std::uint32_t i = 0; i < m_slotCapacity; ++i)
            m_slots[i].nextFree = i + 1 < m_slotCapacity ? i + 1 : INVALID_INDEX;
        m_freeHead = 0;
        m_liveSlotCount.store(0, std::memory_order_relaxed);

        // ワーカーごとのキューを確保する
        m_queues = std::make_unique<WorkerQueue[]>(m_workerCount);
        for (std::uint32_t i = 0; i < m_workerCount; ++i)
            m_queues[i].ring = std::make_unique<JobItem[]>(m_queueCapacity);
        m_queuedCount.store(0, std::memory_order_relaxed);
        m_stopping.store(false, std::memory_order_relaxed);

        // ワーカーが記録を提出する前に、Profilerへワーカー数を伝える
#if HESTIA_PROFILER_ENABLED
        Profiler::SetJobSystemInfo({ m_workerCount, cores.physical, cores.logical });
#endif

        // ジョブの中から窓口を使えるよう、窓口を開いてからワーカーを起動する
        s_instance = this;
        m_workers.reserve(m_workerCount);
        for (std::uint32_t i = 0; i < m_workerCount; ++i)
            m_workers.emplace_back([this, i] { WorkerMain(i); });

        Logger::Log("JobSystem: " + std::to_string(m_workerCount) + " workers (physical cores "
            + std::to_string(cores.physical) + ", logical cores " + std::to_string(cores.logical) + ")");
    }

    void JobSystem::Finalize()
    {
        if (s_instance != this)
            return;

        // 停止要求を立てて全員を起こす。ワーカーは子ジョブを含めて登録が尽きるまで処理してから抜ける
        {
            std::lock_guard lock(m_sleepMutex);
            m_stopping.store(true, std::memory_order_relaxed);
        }
        m_sleepCv.notify_all();
        for (auto& worker : m_workers)
            worker.join();
        m_workers.clear();
        assert(m_liveSlotCount.load(std::memory_order_relaxed) == 0 && m_queuedCount.load(std::memory_order_relaxed) == 0);

        // ワーカーが止まってから窓口を閉じ、プールとキューを解放する
        s_instance = nullptr;
        m_queues.reset();
        m_slots.reset();
        m_workerCount = 0;
    }

    void JobSystem::WaitAll(std::span<const JobHandle> handles)
    {
        for (const auto& handle : handles)
            handle.Wait();
    }

    std::uint32_t JobSystem::GetWorkerCount() noexcept
    {
        assert(s_instance);
        return s_instance->m_workerCount;
    }

    std::uint32_t JobSystem::GetThreadIndex() noexcept
    {
        return t_workerIndex != NO_WORKER ? t_workerIndex : GetWorkerCount();
    }

    std::uint32_t JobSystem::AcquireSlot()
    {
        std::lock_guard lock(m_freeMutex);
        if (m_freeHead == INVALID_INDEX)
            Logger::Fatal("JobSystem: all " + std::to_string(m_slotCapacity)
                + " job slots are in use. Increase JobSystemConfig::slotCapacity");

        const auto slotIndex = m_freeHead;
        m_freeHead = m_slots[slotIndex].nextFree;
        m_liveSlotCount.fetch_add(1, std::memory_order_relaxed);
        return slotIndex;
    }

    void JobSystem::CompleteSlot(std::uint32_t slotIndex, std::uint32_t generation)
    {
        // 完了の公開と空きへの返却を同じロックの中で行う
        // 完了を見たスレッドが次にAcquireSlotでロックを取るのは返却の後になり、完了済みの登録が容量を使わない
        std::lock_guard lock(m_freeMutex);
        m_slots[slotIndex].state.store(MakeState(generation, 0), std::memory_order_release);
        m_slots[slotIndex].nextFree = m_freeHead;
        m_freeHead = slotIndex;
        m_liveSlotCount.fetch_sub(1, std::memory_order_relaxed);
    }

    JobHandle JobSystem::Publish(std::uint32_t slotIndex, std::uint32_t count, bool batch, [[maybe_unused]] JobName name)
    {
        // 停止中に登録できるのは、実行中のジョブの中から（ワーカー上で）だけ
        assert(!m_stopping.load(std::memory_order_relaxed) || t_workerIndex != NO_WORKER);
        // 残数には破棄の分の1を足すため、countは最大値未満
        assert(count < std::numeric_limits<std::uint32_t>::max());

        // 計測の帰属先は、登録したスレッドが記録中のフレームにする
        auto& slot = m_slots[slotIndex];
#if HESTIA_PROFILER_ENABLED
        slot.name = name.value;
        slot.frame = Profiler::GetCurrentFrame();
        slot.enqueueTime = ProfileClock::now();
#endif

        // 世代を進めて公開する。古いJobHandleはここから世代の違いで完了と判定される
        const auto generation = GetGeneration(slot.state.load(std::memory_order_relaxed)) + 1;
        slot.state.store(MakeState(generation, count + 1), std::memory_order_release);

        // Addはワーカー内なら自分のキュー、外部スレッドならRound Robinで選んだキューへ積む
        if (!batch)
            PushRange(t_workerIndex != NO_WORKER ? t_workerIndex : NextQueue(), slotIndex, 0, 1);
        else
        {
            // AddBatchはindexを連続範囲に分け、開始位置を回しながら各キューへ均等に積む
            const auto base = NextQueue();
            for (std::uint32_t k = 0; k < m_workerCount; ++k)
            {
                const auto first = static_cast<std::uint32_t>(static_cast<std::uint64_t>(k) * count / m_workerCount);
                const auto last = static_cast<std::uint32_t>(static_cast<std::uint64_t>(k + 1) * count / m_workerCount);
                if (first < last)
                    PushRange((base + k) % m_workerCount, slotIndex, first, last);
            }
        }

        NotifySleepers(count > 1);
        return JobHandle(slotIndex, generation);
    }

    void JobSystem::PushRange(std::uint32_t queueIndex, std::uint32_t slotIndex, std::uint32_t first, std::uint32_t last)
    {
        auto& queue = m_queues[queueIndex];
        const auto count = last - first;
        std::lock_guard lock(queue.mutex);
        if (static_cast<std::uint64_t>(queue.count) + count > m_queueCapacity)
            Logger::Fatal("JobSystem: the queue of worker " + std::to_string(queueIndex) + " exceeded "
                + std::to_string(m_queueCapacity) + " jobs. Increase JobSystemConfig::queueCapacity");

        // 末尾へ積み、取得側が同じロックの中で減らせるよう、件数も同じロックの中で増やす
        for (auto index = first; index < last; ++index)
            queue.ring[(queue.head + queue.count++) % m_queueCapacity] = { slotIndex, index };
        m_queuedCount.fetch_add(count, std::memory_order_relaxed);
    }

    std::optional<JobSystem::TakenJob> JobSystem::TryPop()
    {
        // ワーカーは自分のキューの新しい側から取る
        const auto self = t_workerIndex;
        if (self != NO_WORKER)
        {
            auto& queue = m_queues[self];
            std::lock_guard lock(queue.mutex);
            if (queue.count > 0)
            {
                --queue.count;
                m_queuedCount.fetch_sub(1, std::memory_order_relaxed);
                return TakenJob{ queue.ring[(queue.head + queue.count) % m_queueCapacity], false };
            }
        }

        // 他のキューの古い側から盗む。まずはロック中のキューを飛ばし、持ち主と取り合わない
        const auto start = self != NO_WORKER ? self + 1 : NextQueue();
        if (const auto job = Steal(start, true))
            return job;

        // try_lockの失敗だけで眠らないよう、ジョブが残っていればlockでもう一周する
        if (m_queuedCount.load(std::memory_order_relaxed) > 0)
            return Steal(start, false);
        return std::nullopt;
    }

    std::optional<JobSystem::TakenJob> JobSystem::Steal(std::uint32_t start, bool tryOnly)
    {
        for (std::uint32_t k = 0; k < m_workerCount; ++k)
        {
            const auto queueIndex = (start + k) % m_workerCount;
            if (queueIndex == t_workerIndex)
                continue;

            auto& queue = m_queues[queueIndex];
            std::unique_lock lock(queue.mutex, std::defer_lock);
            if (tryOnly)
            {
                if (!lock.try_lock())
                    continue;
            }
            else
                lock.lock();

            if (queue.count == 0)
                continue;
            const auto item = queue.ring[queue.head];
            queue.head = (queue.head + 1) % m_queueCapacity;
            --queue.count;
            m_queuedCount.fetch_sub(1, std::memory_order_relaxed);
            // 外部スレッドのHelpWaitは自分のキューを持たないため、盗んだとは数えない
            return TakenJob{ item, t_workerIndex != NO_WORKER };
        }
        return std::nullopt;
    }

    void JobSystem::Execute(const TakenJob& job)
    {
        const auto& item = job.item;
        auto& slot = m_slots[item.slot];
        const auto generation = GetGeneration(slot.state.load(std::memory_order_relaxed));

        // 入れ子のHelpWaitで別のジョブを実行するため、実行中の登録を退避して戻す
        const auto previousSlot = std::exchange(t_executingSlot, item.slot);
        const auto previousGeneration = std::exchange(t_executingGeneration, generation);
        {
            // 計測は呼び出しだけを囲み、完了処理の時間を含めない
#if HESTIA_PROFILER_ENABLED
            const Profiler::JobScope profile(slot.name, slot.frame, slot.enqueueTime, job.stolen);
#endif
            slot.invoke(slot, item.index);
        }
        t_executingSlot = previousSlot;
        t_executingGeneration = previousGeneration;

        // releaseでこのジョブの書き込みを公開し、acquireで最後のジョブが他のジョブの書き込みを引き継ぐ
        // 減算前の残数が2なら、破棄の分の1だけが残り、全ての呼び出しが終わっている
        if (GetRemaining(slot.state.fetch_sub(1, std::memory_order_acq_rel)) != 2)
            return;

        // 破棄を済ませてから完了を公開し、Waitから戻った時点でキャプチャした値も解放済みにする
        slot.destroy(slot);
        CompleteSlot(item.slot, generation);

        // 公開後に起こす。スロットが既に再利用されていても、値が変わっているので待機側は完了と判定する
        slot.state.notify_all();
        NotifySleepers(true);
    }

    void JobSystem::HelpUntil(const JobHandle& handle)
    {
        for (;;)
        {
            if (handle.IsDone())
                return;

            if (const auto job = TryPop())
            {
                Execute(*job);
                continue;
            }

            // 新しいジョブが積まれた場合も、手伝えるよう起きる
            std::unique_lock lock(m_sleepMutex);
            m_sleepCv.wait(lock, [this, &handle]
            {
                return handle.IsDone() || m_queuedCount.load(std::memory_order_relaxed) > 0;
            });
        }
    }

    void JobSystem::NotifySleepers(bool all)
    {
        // 状態の変更後にmutexを一度取って離す。待機側が条件を読んでから眠るまでの間に通知が抜けない
        {
            std::lock_guard lock(m_sleepMutex);
        }
        if (all)
            m_sleepCv.notify_all();
        else
            m_sleepCv.notify_one();
    }

    std::uint32_t JobSystem::NextQueue() noexcept
    {
        return m_roundRobin.fetch_add(1, std::memory_order_relaxed) % m_workerCount;
    }

    void JobSystem::WorkerMain(std::uint32_t workerIndex)
    {
        t_workerIndex = workerIndex;
        SetThreadDescription(GetCurrentThread(), (L"Hestia Worker " + std::to_wstring(workerIndex)).c_str());
#if HESTIA_PROFILER_ENABLED
        Profiler::BeginWorkerThread(workerIndex);
#endif

        for (;;)
        {
            if (const auto job = TryPop())
            {
                Execute(*job);
                continue;
            }

            // 手が空いたので、溜めた計測をロックを待って提出する。眠る前に出すのは、眠っている間に届かないのを防ぐため
#if HESTIA_PROFILER_ENABLED
            Profiler::FlushWorker(true);
#endif

            // 停止要求の後は、キューにも実行中にも登録が残っていなければ抜ける
            std::unique_lock lock(m_sleepMutex);
            const auto finished = [this]
            {
                return m_stopping.load(std::memory_order_relaxed) && m_liveSlotCount.load(std::memory_order_relaxed) == 0;
            };
            m_sleepCv.wait(lock, [this, &finished]
            {
                return m_queuedCount.load(std::memory_order_relaxed) > 0 || finished();
            });
            if (finished())
                return;
        }
    }
}
