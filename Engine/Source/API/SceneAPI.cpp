/*=============================================================================

 File   : SceneAPI.cpp
 Desc   : SceneSystem の操作を Game へ渡すテーブルを作る。

------------------------------------------------------------------------------

 Date   : 2026/11/26
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "API/SceneAPI.h"
#include "Scene/SceneSystem.h"

namespace Hestia
{
    SceneAPI CreateSceneAPI() noexcept
    {
        return { &SceneSystem::GetCurrentSceneName, &SceneSystem::GetCurrentScenePath, &SceneSystem::LoadScene };
    }
}
