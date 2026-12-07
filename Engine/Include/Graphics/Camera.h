/*=============================================================================

 File   : Camera.h
 Desc   : 描画用カメラの Component と更新 Process を定義する。

------------------------------------------------------------------------------

 Date   : 2026/11/26
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _CAMERA_H_
#define _CAMERA_H_

#include <cstddef>
#include <cstdint>

#include "Serialize/SerializeFields.h"
#include "Utility/Include/Math/Matrix4x4_SIMD.h"

namespace Hestia
{
    class Entity;
    struct TransformCache;

    /// @brief ビューのクリア色にSceneの空を重ねるか指定する
    enum class CameraClearMode : std::uint8_t
    {
        ClearColor = 0,
        SkyTexture = 1,
    };

    /// @brief 描画に使う View、Projection、背景の描画モードを保持する
    struct CameraComponent
    {
        Matrix4x4_SIMD m_view = Matrix4x4_SIMD::Identity();
        Matrix4x4_SIMD m_proj = Matrix4x4_SIMD::PerspectiveFovLH(0.8f, 1600.0f / 900.0f, 0.2f, 1600.0f);
        CameraClearMode m_clearMode = CameraClearMode::ClearColor;

        SERIALIZE_FIELDS(
            ("clearMode", &CameraComponent::GetClearMode, &CameraComponent::SetClearMode, InspectorFieldMode::Editable)
        )

    private:
        static std::int32_t GetClearMode(EntityHandle entity);
        static bool SetClearMode(EntityHandle entity, const std::int32_t& mode);
    };

    class CameraProcess
    {
    public:
        /// @brief Transform 更新後に有効な Camera の視点とクリアモードを Graphics へ渡す
        static void Run(std::size_t count, const Entity* entities,
            const TransformCache* transforms, CameraComponent* cameras);
    };
}

#endif // _CAMERA_H_
