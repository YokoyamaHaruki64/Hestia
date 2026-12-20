/*=============================================================================

 File   : ProfilerDetailsBuilderTests.cpp
 Desc   : 詳細表示の親別集約と共通時刻による配置を検証する

------------------------------------------------------------------------------

 Date   : 2026/12/17
 Author : Yokoyama Haruki

=============================================================================*/

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <thread>

#include "Engine/Include/Editor/Profiler/ProfilerDetailsBuilder.h"

namespace Hestia
{
    namespace
    {
        constexpr auto MAIN = static_cast<std::size_t>(ProfileThreadKind::Main);
        constexpr auto RENDER = static_cast<std::size_t>(ProfileThreadKind::Render);
        constexpr auto GPU = static_cast<std::size_t>(ProfileThreadKind::Gpu);

        ProfileClock::time_point AtMs(int ms)
        {
            return ProfileClock::time_point{} + std::chrono::milliseconds(ms);
        }

        double ToMs(ProfileClock::duration duration)
        {
            return std::chrono::duration<double, std::milli>(duration).count();
        }

        // 前後のフレームと時刻が重ならないよう、記録の間を空ける
        void WaitBetweenScopes()
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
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
                { "Background", 11.0, 12.0, NO_PARENT_SCOPE, 0, 2 },
            };
            ProfilerDetailsBuilder details;
            details.BuildGpuDetails(frame);
            details.Sort(ProfilerDetailsBuilder::SortColumn::TotalMs, false);

            // 同じ親の同名Passは1行にまとめ、子も親の配下でまとめる
            const auto& result = details.GetResult();
            const auto& hierarchy = result.threads[GPU];
            ASSERT_EQ(result.hierarchyRoots.size(), 2u);
            const auto& shadow = hierarchy.nodes[result.hierarchyRoots[0].nodeIndex];
            EXPECT_EQ(shadow.name, "Shadow");
            EXPECT_EQ(shadow.calls, 2u);
            EXPECT_DOUBLE_EQ(shadow.totalMs, 7.0);
            EXPECT_DOUBLE_EQ(shadow.selfMs, 4.0);
            ASSERT_EQ(shadow.children.size(), 1u);
            EXPECT_EQ(hierarchy.nodes[shadow.children.front()].calls, 2u);

            // TimelineはGPU時刻のまま全区間を並べる
            ASSERT_EQ(result.timeline.size(), 5u);
            EXPECT_DOUBLE_EQ(result.timeline[3].startMs, 7.0);
            EXPECT_DOUBLE_EQ(result.timeline[3].endMs, 8.0);
            EXPECT_EQ(result.timeline[3].frameId, 9u);
            EXPECT_EQ(result.timelineLaneCounts[GPU], 2u);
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
            details.Sort(ProfilerDetailsBuilder::SortColumn::TotalMs, false);

            // 親が同じ名前なら呼び出しをまとめ、別の親の同名区間は分ける
            const auto& main = details.GetResult().threads[MAIN];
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

        class ProfilerTimelineTests : public testing::Test
        {
        protected:
            void SetUp() override { Profiler::Initialize(); }
            void TearDown() override { Profiler::Shutdown(); }
        };

        TEST_F(ProfilerTimelineTests, ViewCollectsScopesOverlappingTheWindowFromTheSelectedOrigin)
        {
            RecordProperty("target", "ProfilerDetailsBuilder::PrepareTimeline / ProfilerDetailsBuilder::UpdateTimelineView");

            // 選択するフレーム2の前後に、時刻の離れたフレームを記録する
            Profiler::BeginMainFrame(1);
            {
                HE_PROFILE_SCOPE("Before");
                WaitBetweenScopes();
            }
            Profiler::EndMainFrame();
            Profiler::BeginRenderFrame(1);
            Profiler::EndRenderFrame();
            WaitBetweenScopes();

            Profiler::BeginMainFrame(2);
            {
                HE_PROFILE_SCOPE("Editor UI");
                HE_PROFILE_SCOPE("Inspector");
                WaitBetweenScopes();
            }
            Profiler::EndMainFrame();
            Profiler::BeginRenderFrame(2);
            {
                HE_PROFILE_SCOPE("Sync Commands");
                WaitBetweenScopes();
            }
            Profiler::EndRenderFrame();
            WaitBetweenScopes();

            Profiler::BeginMainFrame(3);
            {
                HE_PROFILE_SCOPE("After");
                WaitBetweenScopes();
            }
            Profiler::EndMainFrame();
            Profiler::BeginRenderFrame(3);
            Profiler::EndRenderFrame();

            const Profiler::ReadHistory history;
            const FrameRecord* selected = history.Find(2);
            ASSERT_NE(selected, nullptr);
            ASSERT_EQ(selected->main.scopes.size(), 2u);
            ASSERT_EQ(selected->render.scopes.size(), 1u);
            ProfilerDetailsBuilder details;
            details.PrepareTimeline(*selected, history);
            const auto& result = details.GetResult();

            // 選択フレームの始点が原点になり、前後のフレームの分だけ移動できる範囲が広がる
            const auto origin = std::min(selected->main.start, selected->render.start);
            EXPECT_DOUBLE_EQ(result.durationMs, ToMs(std::max(selected->main.end, selected->render.end) - origin));
            EXPECT_LT(result.historyStartMs, 0.0);
            EXPECT_GT(result.historyEndMs, result.durationMs);

            // 選択フレームの範囲だけを表示すると、前後のフレームのScopeは入らない
            details.UpdateTimelineView(0.0, result.durationMs, history);
            ASSERT_EQ(result.timeline.size(), 3u);
            for (const auto& item : result.timeline)
                EXPECT_EQ(item.frameId, 2u);
            EXPECT_EQ(result.timelineLaneCounts[MAIN], 2u);
            EXPECT_EQ(result.timelineLaneCounts[RENDER], 1u);
            const auto& inspector = result.timeline[1];
            EXPECT_EQ(inspector.name, "Inspector");
            EXPECT_EQ(inspector.thread, ProfileThreadKind::Main);
            EXPECT_EQ(inspector.depth, 1u);
            EXPECT_DOUBLE_EQ(inspector.startMs, ToMs(selected->main.scopes[1].start - origin));
            EXPECT_DOUBLE_EQ(inspector.endMs, ToMs(selected->main.scopes[1].end - origin));
            const auto& commands = result.timeline[2];
            EXPECT_EQ(commands.thread, ProfileThreadKind::Render);
            EXPECT_DOUBLE_EQ(commands.startMs, ToMs(selected->render.scopes[0].start - origin));

            // 表示範囲の端をまたぐScopeは、切り取らずに実際の時刻で残す
            const double middle = (inspector.startMs + inspector.endMs) * 0.5;
            const double inspectorStart = inspector.startMs;
            details.UpdateTimelineView(middle, middle + 0.001, history);
            ASSERT_EQ(result.timeline.size(), 2u);
            EXPECT_EQ(result.timeline[1].name, "Inspector");
            EXPECT_DOUBLE_EQ(result.timeline[1].startMs, inspectorStart);

            // 履歴全体を表示すると、前後のフレームのScopeも同じ原点からの時刻で入る
            details.UpdateTimelineView(result.historyStartMs, result.historyEndMs, history);
            ASSERT_EQ(result.timeline.size(), 5u);
            const auto before = std::ranges::find(result.timeline, std::string_view("Before"),
                &ProfilerDetailsBuilder::TimelineItem::name);
            const auto after = std::ranges::find(result.timeline, std::string_view("After"),
                &ProfilerDetailsBuilder::TimelineItem::name);
            ASSERT_NE(before, result.timeline.end());
            ASSERT_NE(after, result.timeline.end());
            EXPECT_EQ(before->frameId, 1u);
            EXPECT_LT(before->endMs, 0.0);
            EXPECT_EQ(after->frameId, 3u);
            EXPECT_GT(after->startMs, result.durationMs);
        }
    }
}
