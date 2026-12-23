/*=============================================================================

 File   : JobSystem.h
 Desc   : ワーカースレッドでジョブを並列実行し、登録単位のJobHandleで完了を管理する

------------------------------------------------------------------------------

 Date   : 2026/12/21
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _JOB_SYSTEM_H_
#define _JOB_SYSTEM_H_

#include <algorithm>
#include <atomic>
#include <cassert>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <span>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "Profiler/Profiler.h"

namespace Hestia
{
    /// @brief Profilerに表示するジョブ名。文字列は所有しない
    /// @note Profiler::Shutdownまで生存する終端付き文字列（文字列リテラル、Profiler::RegisterScopeNameの戻り値）だけを渡す
    struct JobName
    {
        constexpr explicit JobName(const char* name) noexcept : value(name) {}
        const char* value;
    };

    /// @brief JobSystemの起動設定
    struct JobSystemConfig
    {
        std::uint32_t workerCount = 0;      // 0は物理コア数から自動決定
        std::uint32_t slotCapacity = 1024;  // 同時に未完了でいられる登録の数
        std::uint32_t queueCapacity = 4096; // ワーカー1人のキューに積めるジョブの数
    };

    /// @brief Add・AddBatch・ParallelFor 1回の登録の完了を確かめる値
    /// @note 所有権を持たない。既定値は完了済みとして扱う。JobSystemのFinalize後の操作は契約違反
    class JobHandle
    {
    public:
        JobHandle() = default;

        /// @brief 登録したジョブがすべて終わり、Callableの破棄も済んでいるか返す
        /// @return 完了: true / 未完了: false。trueの後はジョブの書き込みが呼び出しスレッドから見える
        bool IsDone() const noexcept;

        /// @brief 完了まで眠って待つ。ジョブは実行しない
        /// @pre ワーカースレッドから呼ばない
        void Wait() const;

        /// @brief 完了まで、キューのジョブを実行しながら待つ
        /// @pre 実行中のジョブが自分の属する登録を待たない。ジョブ同士が互いを待つ循環を作らない
        void HelpWait() const;

    private:
        friend class JobSystem;

        JobHandle(std::uint32_t slot, std::uint32_t generation) noexcept : m_slot(slot), m_generation(generation) {}

        std::uint32_t m_slot = std::numeric_limits<std::uint32_t>::max();   // 最大値は登録なし
        std::uint32_t m_generation = 0;                                     // 登録時のスロットの世代
    };

    /// @brief Engine内部の処理をワーカースレッドで並列に実行する
    /// @note static窓口はInitializeからFinalizeまでの間だけ使える
    class JobSystem
    {
    public:
        JobSystem() = default;
        ~JobSystem();
        JobSystem(const JobSystem&) = delete;
        JobSystem& operator=(const JobSystem&) = delete;

        /// @brief プールとキューを確保し、ワーカーを起動する
        /// @param config ワーカー数と容量。容量は1以上
        /// @pre 他のJobSystemが初期化されていない
        void Initialize(const JobSystemConfig& config = {});

        /// @brief 登録済みのジョブをすべて処理してからワーカーを停止する
        /// @pre ワーカー以外のスレッドが以後Add・AddBatch・ParallelForを呼ばない
        /// @note 未初期化・終了済みの場合は何もしない
        void Finalize();

        /// @brief func(args...)を1回実行するジョブを登録する
        /// @note funcとargsはdecayした型で値として保持し、1回だけ右辺値として呼ぶ。Move-onlyの型も使える
        template <class F, class... Args>
            requires (!std::is_same_v<std::remove_cvref_t<F>, JobName>)
        static JobHandle Add(F&& func, Args&&... args)
        {
            return Submit<false>(JobName(nullptr), 1, std::forward<F>(func), std::forward<Args>(args)...);
        }

        /// @brief 名前付きでfunc(args...)を1回実行するジョブを登録する
        template <class F, class... Args>
        static JobHandle Add(JobName name, F&& func, Args&&... args)
        {
            return Submit<false>(name, 1, std::forward<F>(func), std::forward<Args>(args)...);
        }

        /// @brief func(index, args...)をindex = 0～count - 1で1回ずつ実行するジョブ群を登録する
        /// @note 1つのfuncと保持した引数を複数のワーカーが同時に共有し、constな左辺値として呼ぶ。
        /// 共有先への書き込みが競合しないようにするのは呼び出し側の責任。countが0なら完了済みのJobHandleを返す
        template <class F, class... Args>
        static JobHandle AddBatch(std::uint32_t count, F&& func, Args&&... args)
        {
            return Submit<true>(JobName(nullptr), count, std::forward<F>(func), std::forward<Args>(args)...);
        }

        /// @brief 名前付きでfunc(index, args...)のジョブ群を登録する
        template <class F, class... Args>
        static JobHandle AddBatch(JobName name, std::uint32_t count, F&& func, Args&&... args)
        {
            return Submit<true>(name, count, std::forward<F>(func), std::forward<Args>(args)...);
        }

        /// @brief [begin, end)をgrain個ずつの連続範囲に分け、func(first, last)を範囲ごとに実行する
        /// @param grain 1ジョブが受け持つ要素数。1以上
        /// @note AddBatchと同じく、funcは複数のワーカーからconstな左辺値として同時に呼ばれる。begin >= endなら完了済みのJobHandleを返す
        template <class F>
        static JobHandle ParallelFor(std::uint32_t begin, std::uint32_t end, std::uint32_t grain, F&& func)
        {
            return ParallelFor(JobName(nullptr), begin, end, grain, std::forward<F>(func));
        }

        /// @brief 名前付きで[begin, end)を分割して実行する
        template <class F>
        static JobHandle ParallelFor(JobName name, std::uint32_t begin, std::uint32_t end, std::uint32_t grain, F&& func)
        {
            using Body = std::decay_t<F>;
            static_assert(std::is_invocable_v<const Body&, std::uint32_t, std::uint32_t>,
                "ParallelFor: func must be invocable as a const lvalue with (std::uint32_t first, std::uint32_t last)");
            assert(grain > 0);
            if (begin >= end)
                return {};

            // 範囲ごとにindexから[first, last)を求め、共有するfuncを呼ぶ
            const auto count = (static_cast<std::uint64_t>(end - begin) + grain - 1) / grain;
            auto range = [begin, end, grain](std::uint32_t index, const Body& body)
            {
                const auto first = static_cast<std::uint64_t>(begin) + static_cast<std::uint64_t>(index) * grain;
                const auto last = std::min<std::uint64_t>(first + grain, end);
                std::invoke(body, static_cast<std::uint32_t>(first), static_cast<std::uint32_t>(last));
            };
            return Submit<true>(name, static_cast<std::uint32_t>(count), std::move(range), std::forward<F>(func));
        }

        /// @brief 各JobHandleを順にWaitする
        /// @pre ワーカースレッドから呼ばない
        static void WaitAll(std::span<const JobHandle> handles);

        /// @brief 起動したワーカーの数を返す
        static std::uint32_t GetWorkerCount() noexcept;

        /// @brief スレッドごとの作業領域を引く番号。ワーカーは 0 から、それ以外のスレッドは GetWorkerCount()
        static std::uint32_t GetThreadIndex() noexcept;

    private:
        friend class JobHandle;

        static constexpr std::uint32_t INVALID_INDEX = std::numeric_limits<std::uint32_t>::max();
        static constexpr std::size_t INLINE_SIZE = 48;      // JobSlotの2ライン目からポインタ2つを除いた大きさ
        static constexpr std::size_t INLINE_ALIGN = 16;

        // Add・AddBatch 1回の登録に1つ使う
        struct alignas(64) JobSlot
        {
            // 1ライン目：全ワーカーがfetch_subで書くため、実行中に読むだけのデータと分ける
            std::atomic<std::uint64_t> state;   // 上位32bit：世代、下位32bit：残数（破棄の分の1を含む）
            std::uint32_t nextFree = INVALID_INDEX; // m_freeMutexの下で、空きスロットのときだけ使う
#if HESTIA_PROFILER_ENABLED
            const char* name = nullptr;             // JobName。nullptrはProfilerで"Job"と表示する
            ProfileFrameRef frame;                  // 登録したスレッドが記録中だったフレーム
            ProfileClock::time_point enqueueTime{}; // キュー待機時間の起点
#endif

            // 2ライン目：登録時に書き、実行中は読むだけ
            alignas(64) void (*invoke)(JobSlot& slot, std::uint32_t index) noexcept = nullptr;
            void (*destroy)(JobSlot& slot) noexcept = nullptr;
            alignas(INLINE_ALIGN) std::byte storage[INLINE_SIZE];   // Callable、または収まらない場合はヒープ上のCallableへのポインタ
        };

        // キューに積む実行単位
        struct JobItem
        {
            std::uint32_t slot;
            std::uint32_t index;
        };

        // キューから取ったジョブ。stolenは他のワーカーのキューから取った
        struct TakenJob
        {
            JobItem item;
            bool stolen;
        };

        // ワーカー1人のキュー。隣のキューとキャッシュラインを共有しない
        struct alignas(64) WorkerQueue
        {
            std::mutex mutex;
            std::unique_ptr<JobItem[]> ring;    // queueCapacity個の固定長リング
            std::uint32_t head = 0;             // 盗む側が取る先頭（古いもの）
            std::uint32_t count = 0;            // 持ち主は末尾（新しいもの）から取る
        };

        // 登録するfuncと引数をまとめて保持する
        template <class F, class... Args>
        struct Callable
        {
            F func;
            std::tuple<Args...> args;
        };

        template <class T>
        static constexpr bool FITS_INLINE = sizeof(T) <= INLINE_SIZE && alignof(T) <= INLINE_ALIGN;

        // スロットに構築したCallableを取り出す
        template <class Stored>
        static Stored& GetStored(JobSlot& slot) noexcept
        {
            if constexpr (FITS_INLINE<Stored>)
                return *std::launder(reinterpret_cast<Stored*>(slot.storage));
            else
                return **std::launder(reinterpret_cast<Stored**>(slot.storage));
        }

        // Addのジョブを、保持した値をムーブして1回だけ呼ぶ
        template <class Stored>
        static void InvokeOnce(JobSlot& slot, std::uint32_t) noexcept
        {
            auto& stored = GetStored<Stored>(slot);
            std::apply([&stored](auto&... args) { std::invoke(std::move(stored.func), std::move(args)...); }, stored.args);
        }

        // AddBatchのジョブを、共有するfuncと引数をconstな左辺値として呼ぶ
        template <class Stored>
        static void InvokeBatch(JobSlot& slot, std::uint32_t index) noexcept
        {
            const auto& stored = GetStored<Stored>(slot);
            std::apply([&stored, index](const auto&... args) { std::invoke(stored.func, index, args...); }, stored.args);
        }

        // スロットのCallableを破棄する
        template <class Stored>
        static void DestroyStored(JobSlot& slot) noexcept
        {
            if constexpr (FITS_INLINE<Stored>)
                GetStored<Stored>(slot).~Stored();
            else
                delete &GetStored<Stored>(slot);
        }

        // Callableをスロットへ構築し、ジョブをキューへ公開する
        template <bool Batch, class F, class... Args>
        static JobHandle Submit(JobName name, std::uint32_t count, F&& func, Args&&... args)
        {
            using Stored = Callable<std::decay_t<F>, std::decay_t<Args>...>;
            if constexpr (Batch)
                static_assert(std::is_invocable_v<const std::decay_t<F>&, std::uint32_t, const std::decay_t<Args>&...>,
                    "AddBatch: func must be invocable as a const lvalue with (std::uint32_t index, const Args&...)");
            else
                static_assert(std::is_invocable_v<std::decay_t<F>, std::decay_t<Args>...>,
                    "Add: func must be invocable as an rvalue with the stored args moved in");

            assert(s_instance);
            if (count == 0)
                return {};

            // ロックはスロットの確保だけで取り、Callableの構築はロックの外で行う
            auto& self = *s_instance;
            const auto slotIndex = self.AcquireSlot();
            auto& slot = self.m_slots[slotIndex];
            if constexpr (FITS_INLINE<Stored>)
                ::new (static_cast<void*>(slot.storage)) Stored{ std::forward<F>(func), std::tuple<std::decay_t<Args>...>(std::forward<Args>(args)...) };
            else
                ::new (static_cast<void*>(slot.storage)) Stored*(new Stored{ std::forward<F>(func), std::tuple<std::decay_t<Args>...>(std::forward<Args>(args)...) });
            // 使わない側を実体化すると、Move-onlyや非constのfuncでコンパイルできないため分岐で選ぶ
            if constexpr (Batch)
                slot.invoke = &InvokeBatch<Stored>;
            else
                slot.invoke = &InvokeOnce<Stored>;
            slot.destroy = &DestroyStored<Stored>;

            return self.Publish(slotIndex, count, Batch, name);
        }

        // 空きスロットを1つ確保する。空きがなければFatal
        std::uint32_t AcquireSlot();
        // 完了を公開し、スロットを空きに戻す
        void CompleteSlot(std::uint32_t slotIndex, std::uint32_t generation);
        // 世代を進めて残数を書き、JobItemをキューへ積んで眠っているスレッドを起こす
        JobHandle Publish(std::uint32_t slotIndex, std::uint32_t count, bool batch, JobName name);
        // 1つのキューへ[first, last)のJobItemをまとめて積む
        void PushRange(std::uint32_t queueIndex, std::uint32_t slotIndex, std::uint32_t first, std::uint32_t last);
        // 自分のキュー、他のキューの順にジョブを1つ取る
        std::optional<TakenJob> TryPop();
        // startから順に他のキューの先頭から1つ盗む。tryOnlyではロック中のキューを飛ばす
        std::optional<TakenJob> Steal(std::uint32_t start, bool tryOnly);
        // ジョブを1つ実行し、登録の最後のジョブなら完了させる
        void Execute(const TakenJob& job);
        // handleが完了するまで、ジョブを実行しながら待つ
        void HelpUntil(const JobHandle& handle);
        // 眠っているワーカーとHelpWaitを起こす
        void NotifySleepers(bool all);
        // Round Robinで次のキューを選ぶ
        std::uint32_t NextQueue() noexcept;
        // ワーカースレッドの本体
        void WorkerMain(std::uint32_t workerIndex);

        static JobSystem* s_instance;

        std::unique_ptr<JobSlot[]> m_slots;                 // m_slotCapacity個の固定長配列。要素は移動しない
        std::unique_ptr<WorkerQueue[]> m_queues;            // m_workerCount本の固定長配列。要素は移動しない
        std::vector<std::thread> m_workers;
        std::uint32_t m_workerCount = 0;
        std::uint32_t m_slotCapacity = 0;
        std::uint32_t m_queueCapacity = 0;

        std::mutex m_freeMutex;
        std::uint32_t m_freeHead = INVALID_INDEX;           // m_freeMutexの下で読み書きする空きリストの先頭

        alignas(64) std::atomic<std::uint32_t> m_liveSlotCount{ 0 };   // 使用中のスロット数。変更はm_freeMutexの下
        alignas(64) std::atomic<std::uint32_t> m_roundRobin{ 0 };      // 外部スレッドからの積み先と盗む開始位置を回す
        alignas(64) std::atomic<std::uint32_t> m_queuedCount{ 0 };     // 全キューの未取得JobItemの数。変更は各キューのmutexの下

        std::mutex m_sleepMutex;
        std::condition_variable m_sleepCv;                  // ワーカーとHelpWaitが眠る場所
        std::atomic<bool> m_stopping{ false };              // Finalizeが立てる停止要求。変更はm_sleepMutexの下
    };
}

#endif // _JOB_SYSTEM_H_
