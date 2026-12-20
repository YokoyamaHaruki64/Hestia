/*=============================================================================

 File   : TimeAPI.h
 Desc   : Game.dll に公開する時間取得・倍率設定 API を定義する。

------------------------------------------------------------------------------

 Date   : 2026/10/07
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _TIME_API_H_
#define _TIME_API_H_

#include <cassert>

#include "Engine/Include/Time/TimeData.h"

namespace Hestia
{
    class TimeSystem;

    /// @brief TimeSystem の時間値と時間倍率の設定を Game へ渡す DLL 境界のテーブル。
    /// @note 時間値は間接呼び出しを避けるため TimeData を直接読む。System と同じスレッドで、System の生存中だけ使う。
    struct TimeAPI
    {
        const TimeData* data = nullptr;                 // 非所有。TimeSystem が所有する

        /// @brief 時間倍率を設定する。
        /// @param scale 有限の非負値。0 は停止。負数・NaN・無限大は拒否する。
        void (*SetTimeScale)(float scale) = nullptr;

        /// @brief 通常更新のスケール適用済み経過時間（秒）。
        float DeltaTime() const { assert(data != nullptr); return data->deltaTime; }

        /// @brief 通常更新の実経過時間（秒）。
        float UnscaledDeltaTime() const { assert(data != nullptr); return data->unscaledDeltaTime; }

        /// @brief 通常更新で累積したスケール適用済み時間（秒）。
        float TotalTime() const { assert(data != nullptr); return data->totalTime; }

        /// @brief 通常更新で累積した実時間（秒）。
        float UnscaledTotalTime() const { assert(data != nullptr); return data->unscaledTotalTime; }

        /// @brief 固定更新のスケール適用済み刻み（秒）。
        float FixedDeltaTime() const { assert(data != nullptr); return data->fixedDeltaTime; }

        /// @brief 固定更新の実時間刻み（秒）。
        float UnscaledFixedDeltaTime() const { assert(data != nullptr); return data->unscaledFixedDeltaTime; }

        /// @brief 現在の時間倍率。
        float TimeScale() const { assert(data != nullptr); return data->timeScale; }
    };

#if defined(HESTIA_ENGINE_INTERNAL)
    /// @brief 初期化済みの TimeSystem に結び付けたテーブルを作る
    TimeAPI CreateTimeAPI(const TimeSystem& system) noexcept;
#endif
}

#endif // _TIME_API_H_
