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

        TEST(ProfilerGpuDetailsTests, AggregatesPassesAndPlacesTimelineInGpuTime)
        {
            FrameRecord frame;
            frame.m_frameId = 9;
            frame.m_validFlags = static_cast<std::uint8_t>(FrameValidFlags::Gpu);
            frame.m_gpu.m_totalMs = 15.0f;
            frame.m_gpu.m_scopes = {
                { "Shadow", 1.0, 5.0, NO_PARENT_SCOPE, 0, 0 },
                { "Cascade", 2.0, 4.0, 0, 1, 0 },
                { "Shadow", 6.0, 9.0, NO_PARENT_SCOPE, 0, 0 },
                { "Cascade", 7.0, 8.0, 2, 1, 0 },
                { "Sky", 11.0, 12.0, NO_PARENT_SCOPE, 0, 2 },
            };
            ProfilerDetailsBuilder details;
            details.BuildGpuDetails(frame);
            details.Sort(ProfilerDetailsBuilder::SortColumn::TotalMs, false);

            constexpr auto gpu = static_cast<std::size_t>(ProfileThreadKind::Gpu);
            const auto& hierarchy = details.m_threads[gpu];
            ASSERT_EQ(details.m_hierarchyRoots.size(), 2u);
            const auto& shadow = hierarchy.m_nodes[details.m_hierarchyRoots[0].m_nodeIndex];
            EXPECT_EQ(shadow.m_name, "Shadow");
            EXPECT_EQ(shadow.m_calls, 2u);
            EXPECT_DOUBLE_EQ(shadow.m_totalMs, 7.0);
            EXPECT_DOUBLE_EQ(shadow.m_selfMs, 4.0);
            ASSERT_EQ(shadow.m_children.size(), 1u);
            EXPECT_EQ(hierarchy.m_nodes[shadow.m_children.front()].m_calls, 2u);
            ASSERT_EQ(details.m_timeline.size(), 5u);
            EXPECT_DOUBLE_EQ(details.m_timeline[3].m_startMs, 7.0);
            EXPECT_DOUBLE_EQ(details.m_timeline[3].m_endMs, 8.0);
            EXPECT_EQ(details.m_timeline[3].m_frameId, 9u);
            EXPECT_EQ(details.m_timelineLaneCounts[gpu], 2u);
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
            details.BuildHierarchy(frame);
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
            frame.m_validFlags = static_cast<std::uint8_t>(FrameValidFlags::Complete);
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
            details.ResetTimeline(frame);
            details.AppendTimelineFrame(frame);

            ASSERT_EQ(details.m_timeline.size(), 3u);
            EXPECT_DOUBLE_EQ(details.m_durationMs, 18.0);
            EXPECT_EQ(details.m_timelineLaneCounts[0], 2u);
            EXPECT_EQ(details.m_timelineLaneCounts[1], 1u);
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

        TEST(ProfilerDetailsBuilderTests, TimelineIncludesOverlappingFramesWithoutChangingHierarchy)
        {
            FrameRecord selected;
            selected.m_frameId = 42;
            selected.m_validFlags = static_cast<std::uint8_t>(FrameValidFlags::Complete);
            selected.m_main.m_start = AtMs(10);
            selected.m_main.m_end = AtMs(23);
            selected.m_main.m_scopes = { { "Update", AtMs(11), AtMs(22) } };
            selected.m_render.m_start = AtMs(27);
            selected.m_render.m_end = AtMs(37);
            selected.m_render.m_scopes = { { "Draw", AtMs(28), AtMs(36) } };

            // 前のRenderは選択範囲の始点をまたぐ。始点で終わるScopeには重なりがない
            FrameRecord earlier;
            earlier.m_frameId = 41;
            earlier.m_validFlags = static_cast<std::uint8_t>(FrameValidFlags::Complete);
            earlier.m_render.m_start = AtMs(5);
            earlier.m_render.m_end = AtMs(18);
            earlier.m_render.m_scopes = {
                { "Before", AtMs(5), AtMs(10) },
                { "Draw", AtMs(8), AtMs(18) },
            };

            // 後のMainは終点をまたぐ。Renderの未提出スロットに残るデータは拾わない
            FrameRecord later;
            later.m_frameId = 44;
            later.m_validFlags = static_cast<std::uint8_t>(FrameValidFlags::Main);
            later.m_main.m_start = AtMs(25);
            later.m_main.m_end = AtMs(46);
            later.m_main.m_scopes = {
                { "Update", AtMs(26), AtMs(41) },
                { "After", AtMs(41), AtMs(45) },
            };
            later.m_render.m_start = AtMs(16);
            later.m_render.m_end = AtMs(20);
            later.m_render.m_scopes = { { "Stale", AtMs(16), AtMs(20) } };

            ProfilerDetailsBuilder details;
            details.BuildHierarchy(selected);
            details.ResetTimeline(selected);
            for (const auto* frame : { &earlier, &selected, &later })
                details.AppendTimelineFrame(*frame);

            ASSERT_EQ(details.m_timeline.size(), 4u);
            EXPECT_DOUBLE_EQ(details.m_durationMs, 27.0);

            const auto& previousRender = details.m_timeline[0];
            EXPECT_EQ(previousRender.m_thread, ProfileThreadKind::Render);
            EXPECT_EQ(previousRender.m_frameId, earlier.m_frameId);
            EXPECT_DOUBLE_EQ(previousRender.m_startMs, -2.0);
            EXPECT_DOUBLE_EQ(previousRender.m_endMs, 8.0);
            EXPECT_LT(details.m_timeline[1].m_startMs, previousRender.m_endMs);

            const auto& nextMain = details.m_timeline[3];
            EXPECT_EQ(nextMain.m_thread, ProfileThreadKind::Main);
            EXPECT_EQ(nextMain.m_frameId, later.m_frameId);
            EXPECT_DOUBLE_EQ(nextMain.m_startMs, 16.0);
            EXPECT_DOUBLE_EQ(nextMain.m_endMs, 31.0);
            EXPECT_LT(details.m_timeline[2].m_startMs, nextMain.m_endMs);

            ASSERT_EQ(details.m_threads[0].m_nodes.size(), 1u);
            EXPECT_EQ(details.m_threads[0].m_nodes.front().m_calls, 1u);
            EXPECT_DOUBLE_EQ(details.m_threads[0].m_nodes.front().m_totalMs, 11.0);
            ASSERT_EQ(details.m_threads[1].m_nodes.size(), 1u);
            EXPECT_EQ(details.m_threads[1].m_nodes.front().m_calls, 1u);
            EXPECT_DOUBLE_EQ(details.m_threads[1].m_nodes.front().m_totalMs, 8.0);
        }
    }
}
