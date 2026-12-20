/*=============================================================================

 File   : TimeData.h
 Desc   : TimeSystem が所有し、DLL 境界から参照する時間値を定義する。

------------------------------------------------------------------------------

 Date   : 2026/10/07
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _TIME_DATA_H_
#define _TIME_DATA_H_

namespace Hestia
{
    /// @brief TimeSystem が所有する時間値。TimeAPI はこのデータを非所有で参照する。
    struct TimeData
    {
        float deltaTime = 0.0f;                 // 秒。unscaledDeltaTimeにtimeScaleを掛けた値
        float unscaledDeltaTime = 0.0f;         // 秒

        float totalTime = 0.0f;                 // 秒。通常更新のdeltaTimeの累積
        float unscaledTotalTime = 0.0f;         // 秒

        float fixedDeltaTime = 0.0f;            // 秒。固定更新の刻みにtimeScaleを掛けた値
        float unscaledFixedDeltaTime = 0.0f;    // 秒。累積時間には加算しない

        float timeScale = 1.0f;                 // 有限の非負値
    };
}

#endif // _TIME_DATA_H_
