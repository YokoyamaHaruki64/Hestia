/*=============================================================================

 File   : GameEngineAPI.h
 Desc   : Engine が GameRuntime に渡す共有 API を定義する。

------------------------------------------------------------------------------

 Date   : 2026/11/16
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _GAME_ENGINE_API_H_
#define _GAME_ENGINE_API_H_

#include "GameCore/Include/API/GameRuntimeAPI.h"
#include "ECSProcessAPI.h"

namespace Hestia
{
    struct TimeAPI;
    struct LogAPI;
    struct AssetAPI;
    struct SceneAPI;
    struct InputAPI;

    /// @brief GameRuntime の生存中に利用できる Engine 所有 API の借用。
    struct GameEngineAPI
    {
        const TimeAPI* time = nullptr;
        const EntityAPI* entity = nullptr;
        const ECSProcessAPI* ecsProcess = nullptr;
        const LogAPI* log = nullptr;
        const AssetAPI* asset = nullptr;
        const SceneAPI* scene = nullptr;
        const InputAPI* input = nullptr;
    };
}

#endif // _GAME_ENGINE_API_H_
