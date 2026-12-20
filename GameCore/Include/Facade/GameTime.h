/*=============================================================================

 File   : GameTime.h
 Desc   : GameRuntime に接続された時間取得・倍率設定を公開する。

------------------------------------------------------------------------------

 Date   : 2026/11/13
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _GAME_CORE_GAME_TIME_H_
#define _GAME_CORE_GAME_TIME_H_

#include "Engine/Include/API/TimeAPI.h"
#include "GameCore/Include/Facade/EngineConnection.h"

namespace HestiaGame
{
    /// @brief Engine が所有する時間状態への Facade。
    /// @note GameRuntime の生存中に同じスレッドで使用する。
    class Time
    {
    public:
        /// @brief 通常更新のスケール適用済み経過時間（秒）を返す。
        static float DeltaTime() { return API().DeltaTime(); }

        /// @brief 通常更新の実経過時間（秒）を返す。
        static float UnscaledDeltaTime() { return API().UnscaledDeltaTime(); }

        /// @brief 通常更新で累積したスケール適用済み時間（秒）を返す。
        static float TotalTime() { return API().TotalTime(); }

        /// @brief 通常更新で累積した実時間（秒）を返す。
        static float UnscaledTotalTime() { return API().UnscaledTotalTime(); }

        /// @brief 固定更新のスケール適用済み刻み（秒）を返す。
        static float FixedDeltaTime() { return API().FixedDeltaTime(); }

        /// @brief 固定更新の実時間刻み（秒）を返す。
        static float UnscaledFixedDeltaTime() { return API().UnscaledFixedDeltaTime(); }

        /// @brief 現在の時間倍率を返す。
        static float TimeScale() { return API().TimeScale(); }

        /// @brief Engine に時間倍率の設定を依頼する。
        /// @param scale 有限の非負値。0 は停止。
        static void SetTimeScale(float scale) { API().SetTimeScale(scale); }

    private:
        // 接続中の Engine の時間テーブル
        static const Hestia::TimeAPI& API() { return *Detail::Engine().time; }
    };
}

#endif // _GAME_CORE_GAME_TIME_H_