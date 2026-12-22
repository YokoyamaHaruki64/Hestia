/*=============================================================================

 File   : TransformAPI.cpp
 Desc   : Transform の個別操作を Engine.dll 内の ECS へ接続する。

------------------------------------------------------------------------------

 Date   : 2026/11/16
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "API/ECSProcess/TransformAPI.h"

#include "ECSProcess/Transform/EntityHierarchy.h"
#include "ECSProcess/Transform/TransformProcess.h"

namespace Hestia
{
    TransformAPI CreateTransformAPI() noexcept
    {
        // 操作の本体は TransformProcess に置き、ここでは Game へ渡すテーブルへ対応付けるだけにする
        return {
            .IsValid = &TransformProcess::IsValid,
            .GetLocalPosition = &TransformProcess::GetLocalPosition,
            .GetLocalRotation = &TransformProcess::GetLocalRotation,
            .GetLocalScale = &TransformProcess::GetLocalScale,
            .SetLocalPosition = &TransformProcess::SetLocalPosition,
            .SetLocalRotation = &TransformProcess::SetLocalRotation,
            .SetLocalScale = &TransformProcess::SetLocalScale,
            .GetWorldPosition = &TransformProcess::GetWorldPosition,
            .GetWorldRotation = &TransformProcess::GetWorldRotation,
            .GetWorldForward = &TransformProcess::GetWorldForward,
            .GetWorldUp = &TransformProcess::GetWorldUp,
            .GetWorldRight = &TransformProcess::GetWorldRight,
            .GetWorldScale = &TransformProcess::GetWorldScale,
            .GetWorldMatrix = &TransformProcess::GetWorldMatrix,
            .SetWorldPosition = &TransformProcess::SetWorldPosition,
            .SetWorldRotation = &TransformProcess::SetWorldRotation,
            .SetWorldScale = &TransformProcess::SetWorldScale,
            .SetWorldMatrix = &TransformProcess::SetWorldMatrix,
            .Translate = &TransformProcess::Translate,
            .Rotate = &TransformProcess::Rotate,
            .Scale = &TransformProcess::Scale,
            .GetParent = &EntityHierarchy::GetParent,
            .SetParent = &TransformProcess::SetParent,
            .GetChildren = &TransformProcess::GetChildren,
            // Game は変更した Entity の一覧を使わないため、成否だけを返す
            .SetStatic = [](EntityHandle entity, bool isStatic) { return TransformProcess::SetStatic(entity, isStatic).has_value(); },
        };
    }
}