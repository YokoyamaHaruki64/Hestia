/*=============================================================================

 File   : EngineConnection.h
 Desc   : Script 向けの Facade が使う Engine の API テーブルへの接続を定義する。

------------------------------------------------------------------------------

 Date   : 2026/12/20
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _GAME_CORE_ENGINE_CONNECTION_H_
#define _GAME_CORE_ENGINE_CONNECTION_H_

#include <cassert>

#include "Engine/Include/API/GameEngineAPI.h"

namespace HestiaGame::Detail
{
    /// @brief Facade が共有する Engine の API テーブルへの接続
    /// @note GameRuntime::Create で接続し、GameRuntime::Finalize で外す。Facade の利用は Runtime の生存中に限る
    struct EngineConnection
    {
        inline static const Hestia::GameEngineAPI* s_api = nullptr;    // GameRuntime が借用する Engine のテーブル。Runtime の寿命外は null
    };

    /// @brief 接続中の Engine の API テーブルを返す
    /// @pre GameRuntime の生存中に呼ぶ（寿命外の呼び出しは契約違反）
    inline const Hestia::GameEngineAPI& Engine() noexcept
    {
        assert(EngineConnection::s_api != nullptr);
        return *EngineConnection::s_api;
    }
}

#endif // _GAME_CORE_ENGINE_CONNECTION_H_
