/*=============================================================================

 File   : ProfilerDetailsBuilderTests.cpp
 Desc   : 詳細表示の親別集約と共通時刻による配置を検証する

------------------------------------------------------------------------------

 Date   : 2026/12/17
 Author : Yokoyama Haruki

=============================================================================*/

#include <gtest/gtest.h>

#include "Engine/Include/Editor/Profiler/ProfilerDetailsBuilder.h"

namespace Hestia
{
    namespace
    {
        ProfileClock::time_point AtMs(int ms)
        {
            return ProfileClock::time_point{} + std::chrono::milliseconds(ms);
        }

        TEST(ProfilerDetailsBuilderTests, AggregatesSameNamedCallsOnlyUnderSameParent)
        {
            FrameRecord frame;
            frame.m_main.m_start = AtMs(0);
            frame.m_main.m_end = AtMs(24);
            frame.m_main.m_scopes = {
                { "ECS", AtMs(1), AtMs(10) },
                { "Process", AtMs(2), AtMs(4), 0, 1 },
                { "Process", AtMs(5), AtMs(8), 0, 1 },
                { "ECS", AtMs(11), AtMs(16) },
                { "Process", AtMs(12), AtMs(14), 3, 1 },
                { "Other", AtMs(17), AtMs(23) },
                { "Process", AtMs(18), AtMs(22), 5, 1 },
            };

            ProfilerDetailsBuilder details;
            details.Build(frame);
            details.Sort(ProfileThreadKind::Main, ProfilerDetailsBuilder::SortColumn::TotalMs, false);

            const auto& main = details.m_threads[0];
            ASSERT_EQ(main.m_roots.size(), 2u);
            const auto& ecs = main.m_nodes[main.m_roots[0]];
            const auto& other = main.m_nodes[main.m_roots[1]];
            EXPECT_EQ(ecs.m_name, "ECS");
            EXPECT_EQ(ecs.m_calls, 2u);
            EXPECT_DOUBLE_EQ(ecs.m_totalMs, 14.0);
            EXPECT_DOUBLE_EQ(ecs.m_selfMs, 7.0);
            ASSERT_EQ(ecs.m_children.size(), 1u);
            const auto& ecsProcess = main.m_nodes[ecs.m_children.front()];
            EXPECT_EQ(ecsProcess.m_name, "Process");
            EXPECT_EQ(ecsProcess.m_calls, 3u);
            EXPECT_DOUBLE_EQ(ecsProcess.m_totalMs, 7.0);
            EXPECT_DOUBLE_EQ(ecsProcess.m_selfMs, 7.0);

            ASSERT_EQ(other.m_children.size(), 1u);
            const auto& otherProcess = main.m_nodes[other.m_children.front()];
            EXPECT_EQ(otherProcess.m_name, "Process");
            EXPECT_EQ(otherProcess.m_calls, 1u);
            EXPECT_DOUBLE_EQ(otherProcess.m_totalMs, 4.0);
        }

        TEST(ProfilerDetailsBuilderTests, TimelinePreservesThreadOffsetsAndDepth)
        {
            FrameRecord frame;
            frame.m_main.m_start = AtMs(10);
            frame.m_main.m_end = AtMs(23);
            frame.m_main.m_scopes = {
                { "Editor UI", AtMs(11), AtMs(21) },
                { "Inspector", AtMs(14), AtMs(18), 0, 1 },
            };
            frame.m_render.m_start = AtMs(8);
            frame.m_render.m_end = AtMs(26);
            frame.m_render.m_scopes = { { "Sync Commands", AtMs(9), AtMs(12) } };

            ProfilerDetailsBuilder details;
            details.Build(frame);

            ASSERT_EQ(details.m_timeline.size(), 3u);
            EXPECT_DOUBLE_EQ(details.m_durationMs, 18.0);
            EXPECT_EQ(details.m_threads[0].m_laneCount, 2u);
            EXPECT_EQ(details.m_threads[1].m_laneCount, 1u);
            const auto& inspector = details.m_timeline[1];
            EXPECT_EQ(inspector.m_thread, ProfileThreadKind::Main);
            EXPECT_EQ(inspector.m_depth, 1u);
            EXPECT_DOUBLE_EQ(inspector.m_startMs, 6.0);
            EXPECT_DOUBLE_EQ(inspector.m_endMs, 10.0);
            const auto& commands = details.m_timeline[2];
            EXPECT_EQ(commands.m_thread, ProfileThreadKind::Render);
            EXPECT_DOUBLE_EQ(commands.m_startMs, 1.0);
            EXPECT_DOUBLE_EQ(commands.m_endMs, 4.0);
        }
    }
}
