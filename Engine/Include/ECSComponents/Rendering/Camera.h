/*=============================================================================

 File   : Camera.h
 Desc   : ゲームカメラの Component のデータを定義する。

------------------------------------------------------------------------------

 Date   : 2026/12/20
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _CAMERA_COMPONENT_H_
#define _CAMERA_COMPONENT_H_

#include <cstdint>

#include "Engine/Include/API/SerializeFields.h"
#include "Graphics/Camera.h"
#include "Utility/Include/Math/MathCommon.h"
#include "Utility/Include/Math/Vector4.h"

namespace Hestia
{
    /// @brief ゲームカメラの透視投影と背景の設定を保持する
    struct Camera
    {
        float fov = CameraProjection{}.fovY / Math::DEG2RAD; // 縦の視野角（度）。CameraProjection はラジアン
        float nearZ = CameraProjection{}.nearZ;
        float farZ = CameraProjection{}.farZ;
        float shadowDistance = 50.0f;                   // 影を描く最大距離。0 以下は影なし
        std::uint32_t cascadeCount = 1;                 // 1〜4 に丸めて使う
        Vector4 cascadeSplits{ 0.25f, 0.25f, 0.25f, 0.25f }; // 有効なカスケード分だけを正規化する区間の重み
        CameraClearMode clearMode = CameraClearMode::ClearColor;

        SERIALIZE_FIELDS(
            ("clearMode", &Camera::GetClearMode, &Camera::SetClearMode)
            ("fov", &Camera::fov)
            ("nearZ", &Camera::nearZ)
            ("farZ", &Camera::farZ)
            ("shadowDistance", &Camera::shadowDistance)
            ("cascadeCount", &Camera::cascadeCount)
            ("cascadeSplits", &Camera::cascadeSplits)
        )

        /// @brief 背景モードを保存・編集用の整数で取得する
        static std::int32_t GetClearMode(EntityHandle entity);
        /// @brief 有効な背景モードを設定する
        static bool SetClearMode(EntityHandle entity, const std::int32_t& mode);
    };
}

#endif // _CAMERA_COMPONENT_H_