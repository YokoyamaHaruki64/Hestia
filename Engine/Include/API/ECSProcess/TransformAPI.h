/*=============================================================================

 File   : TransformAPI.h
 Desc   : Transform の共有 API と Engine 内の個別操作を定義する。

------------------------------------------------------------------------------

 Date   : 2026/11/16
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _TRANSFORM_API_H_
#define _TRANSFORM_API_H_

#include <vector>

#include "Engine/Include/API/EntityHandle.h"
#include "Utility/Include/Math/Matrix4x4_SIMD.h"
#include "Utility/Include/Math/Quaternion.h"
#include "Utility/Include/Math/Vector3.h"

namespace Hestia
{
    /// @brief 親変更時に維持する座標系
    enum class ParentMode
    {
        KeepWorld,
        KeepLocal,
    };

    /// @brief 移動量と回転差分の基準にする座標系
    enum class Space
    {
        World,
        Self,
    };

    /// @brief Engineが提供するTransform操作の関数テーブル
    /// @note Handleと数学型を使い、ECS内の配置はEngine側で解決する
    struct TransformAPI
    {
        bool (*IsValid)(EntityHandle entity) noexcept;
        Vector3 (*GetLocalPosition)(EntityHandle entity);
        Quaternion (*GetLocalRotation)(EntityHandle entity);
        Vector3 (*GetLocalScale)(EntityHandle entity);
        bool (*SetLocalPosition)(EntityHandle entity, const Vector3& position);
        bool (*SetLocalRotation)(EntityHandle entity, const Quaternion& rotation);
        bool (*SetLocalScale)(EntityHandle entity, const Vector3& scale);
        Vector3 (*GetWorldPosition)(EntityHandle entity);
        Quaternion (*GetWorldRotation)(EntityHandle entity);
        Vector3 (*GetWorldForward)(EntityHandle entity);
        Vector3 (*GetWorldUp)(EntityHandle entity);
        Vector3 (*GetWorldRight)(EntityHandle entity);
        Vector3 (*GetWorldScale)(EntityHandle entity);
        Matrix4x4_SIMD (*GetWorldMatrix)(EntityHandle entity);
        bool (*SetWorldPosition)(EntityHandle entity, const Vector3& position);
        bool (*SetWorldRotation)(EntityHandle entity, const Quaternion& rotation);
        bool (*SetWorldScale)(EntityHandle entity, const Vector3& scale);
        bool (*SetWorldMatrix)(EntityHandle entity, const Matrix4x4_SIMD& matrix);
        bool (*Translate)(EntityHandle entity, const Vector3& delta, Space space);
        bool (*Rotate)(EntityHandle entity, const Quaternion& delta, Space space);
        bool (*Scale)(EntityHandle entity, const Vector3& factor);
        EntityHandle (*GetParent)(EntityHandle entity);
        bool (*SetParent)(EntityHandle entity, EntityHandle parent, ParentMode mode);
        std::vector<EntityHandle> (*GetChildren)(EntityHandle entity) = nullptr;
        bool (*SetStatic)(EntityHandle entity, bool isStatic) = nullptr;
    };

#if defined(HESTIA_ENGINE_INTERNAL)
    /// @brief TransformProcess の操作に結び付けたテーブルを作る
    TransformAPI CreateTransformAPI() noexcept;
#endif
}

#endif // _TRANSFORM_API_H_
