/*=============================================================================

 File   : JobSystemTests.cpp
 Desc   : JobSystemの登録・完了・待機・終了の公開契約を検証する

------------------------------------------------------------------------------

 Date   : 2026/12/21
 Author : Yokoyama Haruki

=============================================================================*/

#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <memory>
#include <thread>
#include <vector>

#include "Job/JobSystem.h"

namespace
{
    using Hestia::JobHandle;
    using Hestia::JobName;
    using Hestia::JobSystem;
    using Hestia::JobSystemConfig;

    // 開くまでジョブを止めておく門
    struct Gate
    {
        void Pass() { open.wait(false); }
        void Open()
        {
            open.store(true);
            open.notify_all();
        }

        std::atomic<bool> open{ false };
    };

    // 破棄されたことを記録する。unique_ptrに入れてMove-onlyのキャプチャにする
    struct DestroyMarker
    {
        ~DestroyMarker() { *destroyed = true; }
        bool* destroyed;                    // atomicにしない。完了を見た後に見えることを確かめるため
    };

    // ワーカー数1と4で同じ契約を確かめる
    class JobSystemTest : public ::testing::TestWithParam<std::uint32_t>
    {
    protected:
        void SetUp() override { m_jobs.Initialize(JobSystemConfig{ .workerCount = GetParam() }); }
        void TearDown() override { m_jobs.Finalize(); }

        JobSystem m_jobs;
    };

    INSTANTIATE_TEST_SUITE_P(Workers, JobSystemTest, ::testing::Values(1u, 4u));

    TEST_P(JobSystemTest, CompletionMakesJobWritesVisible)
    {
        RecordProperty("target", "JobHandle::Wait / JobHandle::HelpWait / JobHandle::IsDone");
        EXPECT_EQ(JobSystem::GetWorkerCount(), GetParam());

        // atomicでない値への書き込みが、完了を見た後に必ず見える
        for (int i = 0; i < 200; ++i)
        {
            int waited = 0;
            JobSystem::Add([&waited, i] { waited = i + 1; }).Wait();
            EXPECT_EQ(waited, i + 1);

            int helped = 0;
            JobSystem::Add(JobName("Helped"), [&helped, i] { helped = i + 1; }).HelpWait();
            EXPECT_EQ(helped, i + 1);

            int polled = 0;
            const auto handle = JobSystem::Add([&polled, i] { polled = i + 1; });
            while (!handle.IsDone())
                std::this_thread::yield();
            EXPECT_EQ(polled, i + 1);
        }
    }

    TEST_P(JobSystemTest, AddBatchRunsEachIndexExactlyOnce)
    {
        RecordProperty("target", "JobSystem::AddBatch");

        // 共有する引数のポインタ先へ、indexごとに別の要素へ書く
        for (int repeat = 0; repeat < 20; ++repeat)
        {
            std::vector<std::atomic<int>> hits(1000);
            JobSystem::AddBatch(1000, [](std::uint32_t index, std::atomic<int>* counts)
            {
                counts[index].fetch_add(1, std::memory_order_relaxed);
            }, hits.data()).Wait();

            for (const auto& hit : hits)
                ASSERT_EQ(hit.load(), 1);
        }

        // 0件の登録は何も実行せず、完了済みのHandleを返す
        bool called = false;
        const auto empty = JobSystem::AddBatch(0, [&called](std::uint32_t) { called = true; });
        EXPECT_TRUE(empty.IsDone());
        EXPECT_FALSE(called);
    }

    TEST_P(JobSystemTest, ParallelForCoversTheRangeWithoutGapsOrOverlaps)
    {
        RecordProperty("target", "JobSystem::ParallelFor");
        constexpr std::uint32_t begin = 3;
        constexpr std::uint32_t end = 1003;
        constexpr std::uint32_t grain = 7;

        // 各要素がちょうど1回ずつ処理され、1回の呼び出しはgrain個以下
        std::vector<std::atomic<int>> hits(end + 10);
        std::atomic<bool> oversized{ false };
        JobSystem::ParallelFor(begin, end, grain, [&hits, &oversized](std::uint32_t first, std::uint32_t last)
        {
            if (first >= last || last - first > grain)
                oversized.store(true);
            for (auto i = first; i < last; ++i)
                hits[i].fetch_add(1, std::memory_order_relaxed);
        }).Wait();

        EXPECT_FALSE(oversized.load());
        for (std::uint32_t i = 0; i < hits.size(); ++i)
            ASSERT_EQ(hits[i].load(), i >= begin && i < end ? 1 : 0) << "index " << i;

        // 空の範囲は呼び出さず、完了済みのHandleを返す
        bool called = false;
        const auto empty = JobSystem::ParallelFor(JobName("Empty"), 5, 5, 1, [&called](std::uint32_t, std::uint32_t) { called = true; });
        EXPECT_TRUE(empty.IsDone());
        EXPECT_FALSE(called);
    }

    TEST_P(JobSystemTest, MoveOnlyAndLargeCallablesAreDestroyedBeforeWaitReturns)
    {
        RecordProperty("target", "JobSystem::Add / Callableの保持と破棄");

        // Move-onlyのキャプチャは、Waitから戻った時点で破棄が済んでいる
        bool smallDestroyed = false;
        int smallRan = 0;
        JobSystem::Add([marker = std::make_unique<DestroyMarker>(&smallDestroyed), &smallRan] { smallRan = 1; }).Wait();
        EXPECT_EQ(smallRan, 1);
        EXPECT_TRUE(smallDestroyed);

        // インライン領域に収まらないCallableはヒープに退避して実行し、同じく破棄する
        bool largeDestroyed = false;
        int largeRan = 0;
        std::array<std::byte, 128> payload{};
        payload[127] = std::byte{ 5 };
        JobSystem::Add([marker = std::make_unique<DestroyMarker>(&largeDestroyed), payload, &largeRan]
        {
            largeRan = static_cast<int>(payload[127]);
        }).Wait();
        EXPECT_EQ(largeRan, 5);
        EXPECT_TRUE(largeDestroyed);

        // Move-onlyの引数は値渡しの仮引数へムーブして渡される
        int moved = 0;
        JobSystem::Add([&moved](std::unique_ptr<int> value) { moved = *value; }, std::make_unique<int>(7)).Wait();
        EXPECT_EQ(moved, 7);
    }

    TEST_P(JobSystemTest, NestedAddAndHelpWaitDoNotDeadlock)
    {
        RecordProperty("target", "JobHandle::HelpWait / ジョブ内のAdd");

        // ワーカー1人でも、ジョブの中で登録した子ジョブをHelpWaitで自分が実行して進む
        std::atomic<int> leaves{ 0 };
        JobSystem::AddBatch(8, [](std::uint32_t, std::atomic<int>* counter)
        {
            const auto child = JobSystem::Add([counter]
            {
                JobSystem::Add([counter] { counter->fetch_add(1); }).HelpWait();
            });
            child.HelpWait();
        }, &leaves).Wait();

        EXPECT_EQ(leaves.load(), 8);
    }

    TEST(JobSystemOwnConfig, ReusedSlotKeepsTheOldHandleDone)
    {
        RecordProperty("target", "JobHandle::IsDone / 世代");
        JobSystem jobs;
        jobs.Initialize(JobSystemConfig{ .workerCount = 2, .slotCapacity = 1 });

        // スロットが1つなので、次の登録は必ず同じスロットを再利用する
        const auto old = JobSystem::Add([] {});
        old.Wait();
        Gate gate;
        const auto next = JobSystem::Add([&gate] { gate.Pass(); });

        // 新しい登録が未完了でも、世代の違いから古いHandleは完了と判定される
        EXPECT_TRUE(old.IsDone());
        EXPECT_FALSE(next.IsDone());
        old.Wait();

        gate.Open();
        next.Wait();
        EXPECT_TRUE(next.IsDone());
        jobs.Finalize();
    }

    TEST(JobSystemOwnConfig, SeveralThreadsCanWaitForTheSameHandle)
    {
        RecordProperty("target", "JobHandle::Wait / 複数スレッドからの待機");
        JobSystem jobs;
        jobs.Initialize(JobSystemConfig{ .workerCount = 2 });

        // 未完了のHandleを4つのスレッドが同時に待ち、全員が完了を見て戻る
        Gate gate;
        int value = 0;
        const auto handle = JobSystem::Add([&gate, &value]
        {
            gate.Pass();
            value = 9;
        });

        std::atomic<int> returned{ 0 };
        std::atomic<int> sawValue{ 0 };
        std::vector<std::thread> waiters;
        for (int i = 0; i < 4; ++i)
        {
            waiters.emplace_back([&handle, &value, &returned, &sawValue]
            {
                handle.Wait();
                returned.fetch_add(1);
                if (value == 9)
                    sawValue.fetch_add(1);
            });
        }

        EXPECT_EQ(returned.load(), 0);
        gate.Open();
        for (auto& waiter : waiters)
            waiter.join();

        EXPECT_EQ(returned.load(), 4);
        EXPECT_EQ(sawValue.load(), 4);
        jobs.Finalize();
    }

    TEST(JobSystemOwnConfig, FinalizeRunsChildJobsAddedWhileStopping)
    {
        RecordProperty("target", "JobSystem::Finalize");
        JobSystem jobs;
        jobs.Initialize(JobSystemConfig{ .workerCount = 2 });

        // 実行中のジョブが、停止要求の後に子ジョブを登録する
        Gate gate;
        std::atomic<bool> childRan{ false };
        JobSystem::Add([&gate, &childRan]
        {
            gate.Pass();
            JobSystem::Add([&childRan] { childRan.store(true); });
        });

        // Finalizeが停止要求を立ててワーカーを待っている間に門を開ける
        std::thread opener([&gate]
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            gate.Open();
        });
        jobs.Finalize();
        opener.join();

        // 子ジョブまで処理してからワーカーが止まっている
        EXPECT_TRUE(childRan.load());
    }

    TEST(JobSystemDeathTest, SlotExhaustionIsFatal)
    {
        RecordProperty("target", "JobSystem::Add / スロットの枯渇");

        // スロットが1つの間に2つ目を登録すると、容量を示してFatalで終了する
        EXPECT_EXIT(
            {
                JobSystem jobs;
                jobs.Initialize(JobSystemConfig{ .workerCount = 1, .slotCapacity = 1 });
                Gate gate;
                JobSystem::Add([&gate] { gate.Pass(); });
                JobSystem::Add([] {});
            },
            ::testing::ExitedWithCode(1), "all 1 job slots are in use");
    }

    TEST(JobSystemDeathTest, QueueOverflowIsFatal)
    {
        RecordProperty("target", "JobSystem::AddBatch / キューの容量超過");

        // ワーカー1人のキューに容量を超える数をまとめて積むと、容量を示してFatalで終了する
        EXPECT_EXIT(
            {
                JobSystem jobs;
                jobs.Initialize(JobSystemConfig{ .workerCount = 1, .queueCapacity = 2 });
                JobSystem::AddBatch(3, [](std::uint32_t) {});
            },
            ::testing::ExitedWithCode(1), "exceeded 2 jobs");
    }
}
