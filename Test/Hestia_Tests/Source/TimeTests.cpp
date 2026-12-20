/*=============================================================================

 File   : TimeTests.cpp
 Desc   : TimeSystem と TimeAPI の公開契約を検証する。

------------------------------------------------------------------------------

 Date   : 2026/10/07
 Author : Yokoyama Haruki

=============================================================================*/

#include <gtest/gtest.h>

#include <limits>
#include <type_traits>

#include "Time/TimeSystem.h"
#include "API/TimeAPI.h"

namespace
{
    TEST(TimeSystem, AccumulatesScaledAndUnscaledFrameTime)
    {
        RecordProperty("target", "TimeSystem::Update / TimeSystem::SetTimeScale");
        Hestia::TimeSystem time;
        time.Initialize();
        const Hestia::TimeData& data = time.GetData();

        // 倍率の変更は次の更新から効き、更新済みの累積には遡らない
        time.Update(0.5f);
        Hestia::TimeSystem::SetTimeScale(2.0f);
        time.Update(0.25f);

        EXPECT_FLOAT_EQ(data.deltaTime, 0.5f);
        EXPECT_FLOAT_EQ(data.unscaledDeltaTime, 0.25f);
        EXPECT_FLOAT_EQ(Hestia::TimeSystem::TotalTime(), 1.0f);
        EXPECT_FLOAT_EQ(data.unscaledTotalTime, 0.75f);
        time.Finalize();
    }

    TEST(TimeSystem, FixedUpdatesDoNotAccumulateOrReplaceFrameTime)
    {
        RecordProperty("target", "TimeSystem::UpdateFixed");
        Hestia::TimeSystem time;
        time.Initialize();
        const Hestia::TimeData& data = time.GetData();
        Hestia::TimeSystem::SetTimeScale(0.5f);
        time.Update(0.5f);

        // 固定更新は刻みだけを変え、通常更新の値と累積時間には触れない
        time.UpdateFixed(0.125f);
        time.UpdateFixed(0.125f);

        EXPECT_FLOAT_EQ(data.fixedDeltaTime, 0.0625f);
        EXPECT_FLOAT_EQ(data.unscaledFixedDeltaTime, 0.125f);
        EXPECT_FLOAT_EQ(data.deltaTime, 0.25f);
        EXPECT_FLOAT_EQ(data.unscaledDeltaTime, 0.5f);
        EXPECT_FLOAT_EQ(data.totalTime, 0.25f);
        EXPECT_FLOAT_EQ(data.unscaledTotalTime, 0.5f);
        time.Finalize();
    }

    TEST(TimeSystem, ZeroScalePausesAndCanResume)
    {
        RecordProperty("target", "TimeSystem::SetTimeScale / TimeSystem::Update / TimeSystem::UpdateFixed");
        Hestia::TimeSystem time;
        time.Initialize();
        const Hestia::TimeData& data = time.GetData();

        // 倍率0の間はスケール適用時間だけが止まる
        time.Update(0.5f);
        Hestia::TimeSystem::SetTimeScale(0.0f);
        time.Update(0.25f);
        time.UpdateFixed(0.125f);

        EXPECT_FLOAT_EQ(data.deltaTime, 0.0f);
        EXPECT_FLOAT_EQ(data.fixedDeltaTime, 0.0f);
        EXPECT_FLOAT_EQ(data.unscaledDeltaTime, 0.25f);
        EXPECT_FLOAT_EQ(data.unscaledFixedDeltaTime, 0.125f);
        EXPECT_FLOAT_EQ(data.totalTime, 0.5f);
        EXPECT_FLOAT_EQ(data.unscaledTotalTime, 0.75f);

        // 倍率を戻すと、止まっていた値から累積を再開する
        Hestia::TimeSystem::SetTimeScale(1.0f);
        time.Update(0.25f);
        time.UpdateFixed(0.125f);

        EXPECT_FLOAT_EQ(data.totalTime, 0.75f);
        EXPECT_FLOAT_EQ(data.unscaledTotalTime, 1.0f);
        EXPECT_FLOAT_EQ(data.fixedDeltaTime, 0.125f);
        time.Finalize();
    }

    TEST(TimeSystem, InvalidScalePreservesCurrentScale)
    {
        RecordProperty("target", "TimeSystem::SetTimeScale");
        Hestia::TimeSystem time;
        time.Initialize();
        const Hestia::TimeData& data = time.GetData();
        Hestia::TimeSystem::SetTimeScale(0.5f);

        const float invalidScales[] = {
            -1.0f,
            std::numeric_limits<float>::quiet_NaN(),
            std::numeric_limits<float>::infinity(),
            -std::numeric_limits<float>::infinity()
        };

        for (float scale : invalidScales)
        {
            Hestia::TimeSystem::SetTimeScale(scale);
            EXPECT_FLOAT_EQ(data.timeScale, 0.5f);
        }

        time.Update(0.5f);
        EXPECT_FLOAT_EQ(data.deltaTime, 0.25f);
        time.Finalize();
    }

    TEST(TimeSystem, FinalizeAndInitializeResetTimeAndRegisterInstance)
    {
        RecordProperty("target", "TimeSystem::Finalize / TimeSystem::Initialize");
        static_assert(!std::is_copy_constructible_v<Hestia::TimeSystem>);
        static_assert(!std::is_move_constructible_v<Hestia::TimeSystem>);

        // 前の時計を進めてから破棄する
        {
            Hestia::TimeSystem time;
            time.Initialize();
            Hestia::TimeSystem::SetTimeScale(2.0f);
            time.Update(0.5f);
            time.UpdateFixed(0.125f);
            time.Finalize();
        }

        // 新しい時計は初期値から始まり、static Getter の参照先になる
        Hestia::TimeSystem time;
        time.Initialize();
        const Hestia::TimeData& data = time.GetData();
        EXPECT_FLOAT_EQ(data.timeScale, 1.0f);
        EXPECT_FLOAT_EQ(Hestia::TimeSystem::TotalTime(), 0.0f);
        EXPECT_FLOAT_EQ(data.fixedDeltaTime, 0.0f);
        time.Update(0.25f);
        EXPECT_FLOAT_EQ(Hestia::TimeSystem::TotalTime(), 0.25f);
        time.Finalize();
    }

    TEST(TimeSystem, ResetRestoresGameTimeAndScale)
    {
        RecordProperty("target", "TimeSystem::Reset");
        Hestia::TimeSystem time;
        time.Initialize();
        Hestia::TimeSystem::SetTimeScale(2.0f);
        time.Update(0.5f);

        time.Reset();

        EXPECT_FLOAT_EQ(time.GetData().timeScale, 1.0f);
        EXPECT_FLOAT_EQ(time.GetData().totalTime, 0.0f);
        EXPECT_FLOAT_EQ(time.GetData().unscaledTotalTime, 0.0f);
        time.Finalize();
    }

    TEST(TimeAPI, ReadsLiveSystemDataAndDelegatesScaleChanges)
    {
        RecordProperty("target", "CreateTimeAPI / TimeAPI getters / TimeAPI::SetTimeScale");
        Hestia::TimeSystem time;
        time.Initialize();
        const Hestia::TimeAPI api = Hestia::CreateTimeAPI(time);

        // テーブル経由の倍率変更が稼働中の時計に届く
        api.SetTimeScale(2.0f);
        time.Update(0.25f);
        time.UpdateFixed(0.125f);

        EXPECT_EQ(api.data, &time.GetData());
        EXPECT_FLOAT_EQ(api.TimeScale(), 2.0f);
        EXPECT_FLOAT_EQ(api.DeltaTime(), 0.5f);
        EXPECT_FLOAT_EQ(api.UnscaledDeltaTime(), 0.25f);
        EXPECT_FLOAT_EQ(api.TotalTime(), 0.5f);
        EXPECT_FLOAT_EQ(api.UnscaledTotalTime(), 0.25f);
        EXPECT_FLOAT_EQ(api.FixedDeltaTime(), 0.25f);
        EXPECT_FLOAT_EQ(api.UnscaledFixedDeltaTime(), 0.125f);

        // 時計側の変更もテーブルからそのまま読める
        Hestia::TimeSystem::SetTimeScale(0.5f);
        time.Update(0.5f);
        EXPECT_FLOAT_EQ(api.TimeScale(), 0.5f);
        EXPECT_FLOAT_EQ(api.TotalTime(), 0.75f);
        time.Finalize();
    }
}
