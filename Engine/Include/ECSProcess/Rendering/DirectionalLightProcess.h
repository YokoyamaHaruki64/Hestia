/*=============================================================================

 File   : DirectionalLightProcess.h
 Desc   : 平行光の描画情報を Graphics へ提出する Process を定義する。

------------------------------------------------------------------------------

 Date   : 2026/12/20
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _DIRECTIONAL_LIGHT_PROCESS_H_
#define _DIRECTIONAL_LIGHT_PROCESS_H_

#include <cstddef>

#include "ECS/ECSProcessExecution.h"
#include "ECSComponents/Rendering/DirectionalLight.h"

namespace Hestia
{
    class Entity;
    struct TransformCache;
#if HESTIA_EDITOR
    class InspectorBuilder;
    class InspectorLayout;
#endif

    class DirectionalLightProcess
    {
    public:
        /// @brief Transform 更新後の有効な平行光を Graphics へ提出する
        static void Run(std::size_t count, const Entity* entities,
            Read<TransformCache> transforms, Read<DirectionalLight> lights);

#if HESTIA_EDITOR
        /// @brief 光の色と強度を編集する Inspector を定義する
        static InspectorLayout BuildInspector(InspectorBuilder builder);
#endif
    };
}

#endif // _DIRECTIONAL_LIGHT_PROCESS_H_