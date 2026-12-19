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
            frame.frameId = 9;
            frame.validFlags = static_cast<std::uint8_t>(FrameValidFlags::Gpu);
            frame.gpu.totalMs = 15.0f;
            frame.gpu.scopes = {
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
            const auto& hierarchy = details.threads[gpu];
            ASSERT_EQ(details.hierarchyRoots.size(), 2u);
            const auto& shadow = hierarchy.nodes[details.hierarchyRoots[0].nodeIndex];
            EXPECT_EQ(shadow.name, "Shadow");
            EXPECT_EQ(shadow.calls, 2u);
            EXPECT_DOUBLE_EQ(shadow.totalMs, 7.0);
            EXPECT_DOUBLE_EQ(shadow.selfMs, 4.0);
            ASSERT_EQ(shadow.children.size(), 1u);
            EXPECT_EQ(hierarchy.nodes[shadow.children.front()].calls, 2u);
            ASSERT_EQ(details.timeline.size(), 5u);
            EXPECT_DOUBLE_EQ(details.timeline[3].startMs, 7.0);
            EXPECT_DOUBLE_EQ(details.timeline[3].endMs, 8.0);
            EXPECT_EQ(details.timeline[3].frameId, 9u);
            EXPECT_EQ(details.timelineLaneCounts[gpu], 2u);
        }

        TEST(ProfilerDetailsBuilderTests, AggregatesSameNamedCallsOnlyUnderSameParent)
        {
            FrameRecord frame;
            frame.main.start = AtMs(0);
            frame.main.end = AtMs(24);
            frame.main.scopes = {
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

            const auto& main = details.threads[0];
            ASSERT_EQ(main.roots.size(), 2u);
            const auto& ecs = main.nodes[main.roots[0]];
            const auto& other = main.nodes[main.roots[1]];
            EXPECT_EQ(ecs.name, "ECS");
            EXPECT_EQ(ecs.calls, 2u);
            EXPECT_DOUBLE_EQ(ecs.totalMs, 14.0);
            EXPECT_DOUBLE_EQ(ecs.selfMs, 7.0);
            ASSERT_EQ(ecs.children.size(), 1u);
            const auto& ecsProcess = main.nodes[ecs.children.front()];
            EXPECT_EQ(ecsProcess.name, "Process");
            EXPECT_EQ(ecsProcess.calls, 3u);
            EXPECT_DOUBLE_EQ(ecsProcess.totalMs, 7.0);
            EXPECT_DOUBLE_EQ(ecsProcess.selfMs, 7.0);

            ASSERT_EQ(other.children.size(), 1u);
            const auto& otherProcess = main.nodes[other.children.front()];
            EXPECT_EQ(otherProcess.name, "Process");
            EXPECT_EQ(otherProcess.calls, 1u);
            EXPECT_DOUBLE_EQ(otherProcess.totalMs, 4.0);
        }

        TEST(ProfilerDetailsBuilderTests, TimelinePreservesThreadOffsetsAndDepth)
        {
            FrameRecord frame;
            frame.validFlags = static_cast<std::uint8_t>(FrameValidFlags::Complete);
            frame.main.start = AtMs(10);
            frame.main.end = AtMs(23);
            frame.main.scopes = {
                { "Editor UI", AtMs(11), AtMs(21) },
                { "Inspector", AtMs(14), AtMs(18), 0, 1 },
            };
            frame.render.start = AtMs(8);
            frame.render.end = AtMs(26);
            frame.render.scopes = { { "Sync Commands", AtMs(9), AtMs(12) } };

            ProfilerDetailsBuilder details;
            details.ResetTimeline(frame);
            details.AppendTimelineFrame(frame);

            ASSERT_EQ(details.timeline.size(), 3u);
            EXPECT_DOUBLE_EQ(details.durationMs, 18.0);
            EXPECT_EQ(details.timelineLaneCounts[0], 2u);
            EXPECT_EQ(details.timelineLaneCounts[1], 1u);
            const auto& inspector = details.timeline[1];
            EXPECT_EQ(inspector.thread, ProfileThreadKind::Main);
            EXPECT_EQ(inspector.depth, 1u);
            EXPECT_DOUBLE_EQ(inspector.startMs, 6.0);
            EXPECT_DOUBLE_EQ(inspector.endMs, 10.0);
            const auto& commands = details.timeline[2];
            EXPECT_EQ(commands.thread, ProfileThreadKind::Render);
            EXPECT_DOUBLE_EQ(commands.startMs, 1.0);
            EXPECT_DOUBLE_EQ(commands.endMs, 4.0);
        }

        TEST(ProfilerDetailsBuilderTests, TimelineIncludesOverlappingFramesWithoutChangingHierarchy)
        {
            FrameRecord selected;
            selected.frameId = 42;
            selected.validFlags = static_cast<std::uint8_t>(FrameValidFlags::Complete);
            selected.main.start = AtMs(10);
            selected.main.end = AtMs(23);
            selected.main.scopes = { { "Update", AtMs(11), AtMs(22) } };
            selected.render.start = AtMs(27);
            selected.render.end = AtMs(37);
            selected.render.scopes = { { "Draw", AtMs(28), AtMs(36) } };

            // 前のRenderは選択範囲の始点をまたぐ。始点で終わるScopeには重なりがない
            FrameRecord earlier;
            earlier.frameId = 41;
            earlier.validFlags = static_cast<std::uint8_t>(FrameValidFlags::Complete);
            earlier.render.start = AtMs(5);
            earlier.render.end = AtMs(18);
            earlier.render.scopes = {
                { "Before", AtMs(5), AtMs(10) },
                { "Draw", AtMs(8), AtMs(18) },
            };

            // 後のMainは終点をまたぐ。Renderの未提出スロットに残るデータは拾わない
            FrameRecord later;
            later.frameId = 44;
            later.validFlags = static_cast<std::uint8_t>(FrameValidFlags::Main);
            later.main.start = AtMs(25);
            later.main.end = AtMs(46);
            later.main.scopes = {
                { "Update", AtMs(26), AtMs(41) },
                { "After", AtMs(41), AtMs(45) },
            };
            later.render.start = AtMs(16);
            later.render.end = AtMs(20);
            later.render.scopes = { { "Stale", AtMs(16), AtMs(20) } };

            ProfilerDetailsBuilder details;
            details.BuildHierarchy(selected);
            details.ResetTimeline(selected);
            for (const auto* frame : { &earlier, &selected, &later })
                details.AppendTimelineFrame(*frame);

            ASSERT_EQ(details.timeline.size(), 4u);
            EXPECT_DOUBLE_EQ(details.durationMs, 27.0);

            const auto& previousRender = details.timeline[0];
            EXPECT_EQ(previousRender.thread, ProfileThreadKind::Render);
            EXPECT_EQ(previousRender.frameId, earlier.frameId);
            EXPECT_DOUBLE_EQ(previousRender.startMs, -2.0);
            EXPECT_DOUBLE_EQ(previousRender.endMs, 8.0);
            EXPECT_LT(details.timeline[1].startMs, previousRender.endMs);

            const auto& nextMain = details.timeline[3];
            EXPECT_EQ(nextMain.thread, ProfileThreadKind::Main);
            EXPECT_EQ(nextMain.frameId, later.frameId);
            EXPECT_DOUBLE_EQ(nextMain.startMs, 16.0);
            EXPECT_DOUBLE_EQ(nextMain.endMs, 31.0);
            EXPECT_LT(details.timeline[2].startMs, nextMain.endMs);

            ASSERT_EQ(details.threads[0].nodes.size(), 1u);
            EXPECT_EQ(details.threads[0].nodes.front().calls, 1u);
            EXPECT_DOUBLE_EQ(details.threads[0].nodes.front().totalMs, 11.0);
            ASSERT_EQ(details.threads[1].nodes.size(), 1u);
            EXPECT_EQ(details.threads[1].nodes.front().calls, 1u);
            EXPECT_DOUBLE_EQ(details.threads[1].nodes.front().totalMs, 8.0);
        }
    }
}
