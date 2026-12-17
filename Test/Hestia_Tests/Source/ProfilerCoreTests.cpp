/*=============================================================================

 File   : ProfilerCoreTests.cpp
 Desc   : Profilerの履歴公開と失効条件を検証する

------------------------------------------------------------------------------

 Date   : 2026/12/17
 Author : Yokoyama Haruki

=============================================================================*/

#include <gtest/gtest.h>

#include <latch>
#include <numeric>
#include <thread>

#include "Engine/Include/Profiler/Profiler.h"
#include "Engine/Include/Graphics/DX12Resources.h"

namespace Hestia
{
    namespace
    {
        class ProfilerCoreTests : public testing::Test
        {
        protected:
            void SetUp() override { Profiler::Initialize(); }
            void TearDown() override { Profiler::Shutdown(); }

            void RecordFrame(std::uint64_t frameId)
            {
                Profiler::BeginMainFrame(frameId);
                Profiler::EndMainFrame();
                Profiler::BeginRenderFrame(frameId);
                Profiler::EndRenderFrame();
            }
        };

        using ProfilerPhase2CoreTests = ProfilerCoreTests;

        TEST_F(ProfilerPhase2CoreTests, PublishesCpuBeforeMergingDelayedGpuResult)
        {
            RecordFrame(1);
            std::uint64_t revision;
            {
                const Profiler::ReadHistory history;
                const auto* frame = history.Find(1);
                ASSERT_NE(frame, nullptr);
                EXPECT_FALSE(frame->HasGpu());
                revision = history.GetRevision();
            }

            GpuFrameRecord gpu;
            gpu.m_workMs = 2.5f;
            Profiler::SubmitGpuFrame(1, gpu);

            const Profiler::ReadHistory history;
            const auto* frame = history.Find(1);
            ASSERT_NE(frame, nullptr);
            EXPECT_TRUE(frame->HasGpu());
            EXPECT_FLOAT_EQ(frame->m_gpu.m_workMs, 2.5f);
            EXPECT_GT(history.GetRevision(), revision);
        }

        TEST_F(ProfilerPhase2CoreTests, RejectsGpuResultsAfterSlotReuseAndReset)
        {
            RecordFrame(1);
            RecordFrame(HISTORY_SIZE + 1);
            Profiler::SubmitGpuFrame(1, {});
            {
                const Profiler::ReadHistory history;
                const auto* frame = history.Find(HISTORY_SIZE + 1);
                ASSERT_NE(frame, nullptr);
                EXPECT_FALSE(frame->HasGpu());
            }

            Profiler::Reset();
            Profiler::SubmitGpuFrame(HISTORY_SIZE + 1, {});
            const Profiler::ReadHistory history;
            EXPECT_EQ(history.GetNewestFrameId(), 0u);
            history.ForEachSubmittedFrame([](const FrameRecord&) { ADD_FAILURE(); });
        }

        TEST_F(ProfilerPhase2CoreTests, LivePublishesMatchedFramesWithoutChangingHistory)
        {
            constexpr auto liveMode = ProfileRecordMode::LiveStatsOnly;
            RecordFrame(1);
            std::uint64_t revision;
            std::uint64_t scopeRevision;
            {
                const Profiler::ReadHistory history;
                revision = history.GetRevision();
                scopeRevision = history.GetScopeRevision();
            }

            // 同じ数値の履歴IDがあっても、LiveのMainとRenderだけを合流する
            Profiler::BeginMainFrame(1, liveMode);
            EXPECT_FALSE(Profiler::WantsEcsStats());
            Profiler::EndMainFrame();
            Profiler::BeginMainFrame(2, liveMode);
            Profiler::EndMainFrame();
            Profiler::BeginRenderFrame(1, liveMode);
            MemoryStats memory;
            memory.m_ramPrivateBytes = 1234;
            Profiler::SubmitMemoryStats(memory);
            Profiler::EndRenderFrame();
            Profiler::SetFrameInterval(1, 0.016f, liveMode);
            {
                const auto live = Profiler::ReadLiveStats();
                ASSERT_TRUE(live);
                EXPECT_EQ(live->m_mode, liveMode);
                EXPECT_EQ(live->m_frameId, 1u);
                EXPECT_FLOAT_EQ(live->m_frameTimeMs, 16.0f);
                ASSERT_TRUE(live->m_memory);
                EXPECT_EQ(live->m_memory->m_ramPrivateBytes, 1234u);
            }

            Profiler::BeginRenderFrame(2, liveMode);
            Profiler::EndRenderFrame();
            GpuFrameRecord gpu;
            gpu.m_workMs = 3.0f;
            Profiler::SubmitGpuFrame(1, gpu, liveMode);
            const auto live = Profiler::ReadLiveStats();
            ASSERT_TRUE(live);
            EXPECT_EQ(live->m_frameId, 2u);
            EXPECT_EQ(live->m_gpuWorkMs, 3.0f);

            // 比較対象の履歴にはLiveの値や有効ビットが混入しない
            const Profiler::ReadHistory history;
            const auto* frame = history.Find(1);
            ASSERT_NE(frame, nullptr);
            EXPECT_EQ(history.GetRevision(), revision);
            EXPECT_EQ(history.GetScopeRevision(), scopeRevision);
            EXPECT_EQ(history.GetOldestFrameId(), 1u);
            EXPECT_EQ(history.GetNewestFrameId(), 1u);
            EXPECT_FALSE(frame->HasGpu());
            EXPECT_FALSE(frame->Has(FrameValidFlags::Memory));
            EXPECT_EQ(history.Find(2), nullptr);
        }

        TEST_F(ProfilerPhase2CoreTests, OffAndNewLiveCaptureDiscardOldGpuResults)
        {
            constexpr auto liveMode = ProfileRecordMode::LiveStatsOnly;
            Profiler::BeginMainFrame(1, liveMode);
            Profiler::EndMainFrame();
            Profiler::BeginMainFrame(0, ProfileRecordMode::Off);
            Profiler::BeginRenderFrame(1, liveMode);
            Profiler::EndRenderFrame();
            EXPECT_FALSE(Profiler::ReadLiveStats());

            Profiler::BeginMainFrame(2, liveMode);
            Profiler::EndMainFrame();
            Profiler::BeginRenderFrame(2, liveMode);
            Profiler::EndRenderFrame();
            GpuFrameRecord gpu;
            gpu.m_workMs = 9.0f;
            Profiler::SubmitGpuFrame(1, gpu, liveMode);
            const auto live = Profiler::ReadLiveStats();
            ASSERT_TRUE(live);
            EXPECT_EQ(live->m_frameId, 2u);
            EXPECT_FALSE(live->m_gpuWorkMs);
        }

        TEST_F(ProfilerPhase2CoreTests, MatchesViewByTargetKeyWithoutCountingShadowsTwice)
        {
            Profiler::BeginMainFrame(1);
            Profiler::EndMainFrame();
            Profiler::BeginRenderFrame(1);
            {
                const Profiler::RenderStatsScope camera("Same camera name", RenderStatsKind::Camera, 10);
                RenderCounters render;
                render.m_drawCalls = 2;
                Profiler::SubmitRenderCounters(render);
                {
                    const Profiler::RenderStatsScope shadow("Light", RenderStatsKind::LightShadow);
                    const Profiler::RenderStatsScope cascade("Cascade", RenderStatsKind::Pass);
                    render.m_drawCalls = 3;
                    Profiler::SubmitRenderCounters(render);
                }
            }
            {
                const Profiler::RenderStatsScope camera("Same camera name", RenderStatsKind::Camera, 20);
                RenderCounters render;
                render.m_drawCalls = 8;
                Profiler::SubmitRenderCounters(render);
            }
            Profiler::EndRenderFrame();

            const auto stats = Profiler::ReadLiveStats(10);
            ASSERT_TRUE(stats);
            EXPECT_TRUE(stats->m_hasView);
            EXPECT_EQ(stats->m_mode, ProfileRecordMode::FullHistory);
            EXPECT_EQ(stats->m_render.m_drawCalls, 5u);
            EXPECT_EQ(stats->m_shadowDrawCalls, 3u);
        }

        TEST_F(ProfilerCoreTests, RingRejectsRenderSubmissionAfterItsSlotIsReused)
        {
            // Render側だけを保留し、同じ添字へ次周のフレームを書き込む
            Profiler::BeginMainFrame(1);
            Profiler::EndMainFrame();
            std::latch started(1);
            std::latch resume(1);
            std::thread render([&]
            {
                Profiler::BeginRenderFrame(1);
                started.count_down();
                resume.wait();
                Profiler::EndRenderFrame();
            });
            started.wait();
            for (std::uint64_t id = 2; id <= HISTORY_SIZE + 1; ++id)
                RecordFrame(id);
            resume.count_down();
            render.join();

            const Profiler::ReadHistory history;
            EXPECT_EQ(history.Find(1), nullptr);
            ASSERT_NE(history.Find(2), nullptr);
            ASSERT_NE(history.Find(HISTORY_SIZE + 1), nullptr);
            EXPECT_EQ(history.GetOldestFrameId(), 2);
            EXPECT_EQ(history.GetNewestFrameId(), HISTORY_SIZE + 1);
        }

        TEST_F(ProfilerCoreTests, PublishesBothThreadsAndComputesUnclassifiedTime)
        {
            Profiler::BeginMainFrame(1);
            {
                HE_PROFILE_BREAKDOWN(MainBreakdownCategory::FixedUpdate);
                HE_PROFILE_SCOPE("Nested");
            }
            Profiler::EndMainFrame();
            {
                const Profiler::ReadHistory history;
                EXPECT_EQ(history.Find(1), nullptr);
            }

            Profiler::BeginRenderFrame(1);
            Profiler::EndRenderFrame();
            Profiler::SetFrameInterval(1, 0.02f);

            const Profiler::ReadHistory history;
            const auto* frame = history.Find(1);
            ASSERT_NE(frame, nullptr);
            EXPECT_FLOAT_EQ(frame->m_frameTimeMs, 20.0f);
            const auto& main = frame->m_main;
            EXPECT_FLOAT_EQ(main.m_totalMs, std::accumulate(main.m_breakdown.begin(), main.m_breakdown.end(), 0.0f));
            EXPECT_FLOAT_EQ(frame->m_render.m_totalMs,
                frame->m_render.m_breakdown[static_cast<std::size_t>(RenderBreakdownCategory::Others)]);
            ASSERT_EQ(main.m_scopes.size(), 2u);
            EXPECT_EQ(main.m_scopes[1].m_parentIndex, 0u);
        }

        TEST_F(ProfilerCoreTests, SeparatesSameNamedCamerasAndCountsCascadeAndForwardWorkOnce)
        {
            Profiler::BeginMainFrame(1);
            Profiler::EndMainFrame();
            Profiler::BeginRenderFrame(1);
            {
                HE_PROFILE_RENDER_STATS("Camera", RenderStatsKind::Camera);
                {
                    HE_PROFILE_RENDER_STATS("Sun", RenderStatsKind::LightShadow);
                    {
                        HE_PROFILE_RENDER_STATS("Cascade 0", RenderStatsKind::Pass);
                        HE_PROFILE_SUBMIT_RENDER((RenderCounters{ 1, 1, 2, 4, 8 }));
                        HE_PROFILE_SUBMIT_CULLING((CullingCounters{ 8, 3, 4, 2 }));
                    }
                    {
                        HE_PROFILE_RENDER_STATS("Cascade 1", RenderStatsKind::Pass);
                        HE_PROFILE_SUBMIT_RENDER((RenderCounters{ 2, 2, 2, 4, 8 }));
                    }
                }
            }
            {
                HE_PROFILE_RENDER_STATS("Camera", RenderStatsKind::Camera);
                {
                    HE_PROFILE_RENDER_STATS("Forward Opaque", RenderStatsKind::Pass);
                    HE_PROFILE_SUBMIT_RENDER((RenderCounters{ 3, 3, 6, 12, 24 }));
                    HE_PROFILE_SUBMIT_CULLING((CullingCounters{ 8, 5, 4, 1 }));
                }
            }
            Profiler::EndRenderFrame();

            const Profiler::ReadHistory history;
            const auto* frame = history.Find(1);
            ASSERT_NE(frame, nullptr);
            const auto& stats = frame->m_renderStats;
            ASSERT_EQ(stats.size(), 6u);
            EXPECT_EQ(stats[0].m_name, stats[4].m_name);
            EXPECT_EQ(stats[0].m_parentIndex, NO_RENDER_STATS);
            EXPECT_EQ(stats[4].m_parentIndex, NO_RENDER_STATS);
            EXPECT_EQ(stats[2].m_parentIndex, 1u);
            EXPECT_EQ(stats[3].m_parentIndex, 1u);
            EXPECT_EQ(stats[5].m_parentIndex, 4u);
            EXPECT_EQ(stats[1].m_render.m_drawCalls, 3u);
            EXPECT_EQ(stats[0].m_render.m_vertices, 16u);
            EXPECT_EQ(stats[4].m_render.m_vertices, 24u);
            EXPECT_EQ(frame->m_renderTotal.m_drawCalls, 6u);
            EXPECT_EQ(frame->m_renderTotal.m_vertices, 40u);
            EXPECT_EQ(frame->m_cullingTotal.m_staticCandidates, 16u);
            EXPECT_EQ(frame->m_cullingTotal.m_staticVisible, 8u);
            EXPECT_EQ(frame->m_cullingTotal.m_dynamicVisible, 3u);
        }

        TEST(SubMeshUniqueVertexCountTests, CountsRepeatedIndicesOncePerRange)
        {
            Mesh mesh{};
            mesh.m_positions.resize(5);
            mesh.m_indices = { 0, 2, 3, 0, 3, 1, 1, 3, 4 };
            mesh.m_subMeshes = { { 0, 6, 0 }, { 6, 3, 1 } };
            EXPECT_EQ(DX12Resources::CountSubMeshVertices(mesh), (std::vector<std::uint32_t>{ 4, 3 }));
        }

        TEST(SubMeshUniqueVertexCountTests, ImplicitRangeCountsAllReferencedVertices)
        {
            Mesh mesh{};
            mesh.m_positions.resize(4);
            mesh.m_indices = { 0, 1, 2, 0, 2, 3 };
            EXPECT_EQ(DX12Resources::CountSubMeshVertices(mesh), (std::vector<std::uint32_t>{ 4 }));

            // 描画範囲に現れない頂点は集計しない
            mesh.m_positions.resize(5);
            EXPECT_EQ(DX12Resources::CountSubMeshVertices(mesh), (std::vector<std::uint32_t>{ 4 }));
        }

        TEST_F(ProfilerCoreTests, ZeroFrameIsInactiveAndResetRejectsPreviousSession)
        {
            RecordFrame(1);
            Profiler::BeginMainFrame(2);
            Profiler::EndMainFrame();
            Profiler::BeginRenderFrame(2);
            Profiler::Reset();
            Profiler::EndRenderFrame();

            Profiler::BeginMainFrame(0);
            {
                HE_PROFILE_BREAKDOWN(MainBreakdownCategory::ECS);
                HE_PROFILE_SCOPE("Inactive");
            }
            Profiler::EndMainFrame();
            Profiler::BeginRenderFrame(0);
            Profiler::EndRenderFrame();
            RecordFrame(3);

            const Profiler::ReadHistory history;
            EXPECT_EQ(history.Find(0), nullptr);
            EXPECT_EQ(history.Find(1), nullptr);
            EXPECT_EQ(history.Find(2), nullptr);
            ASSERT_NE(history.Find(3), nullptr);
            EXPECT_TRUE(history.Find(3)->m_main.m_scopes.empty());
            EXPECT_EQ(history.GetOldestFrameId(), 3);
        }
    }
}
