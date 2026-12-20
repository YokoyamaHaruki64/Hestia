/*=============================================================================

 File   : CameraProcess.h
 Desc   : ゲームカメラの視点とクリアモードを Graphics へ渡す Process を定義する。

------------------------------------------------------------------------------

 Date   : 2026/12/20
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _CAMERA_PROCESS_H_
#define _CAMERA_PROCESS_H_

#include <cstddef>

#include "ECS/ECSProcessExecution.h"
#include "ECSComponents/Rendering/Camera.h"

namespace Hestia
{
    class Entity;
    struct TransformCache;
#if HESTIA_EDITOR
    class InspectorBuilder;
    class InspectorLayout;
#endif

    class CameraProcess
    {
    public:
        /// @brief Transform 更新後に有効な Camera の視点とクリアモードを Graphics へ渡す
        static void Run(std::size_t count, const Entity* entities,
            Read<TransformCache> transforms, Write<Camera> cameras);

#if HESTIA_EDITOR
        /// @brief 投影、背景、影の設定を編集する Inspector を定義する
        static InspectorLayout BuildInspector(InspectorBuilder builder);
#endif
    };
}

#endif // _CAMERA_PROCESS_H_