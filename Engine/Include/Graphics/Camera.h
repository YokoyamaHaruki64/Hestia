/*=============================================================================

 File   : Camera.h
 Desc   : 描画用カメラの Component と更新 Process を定義する。

------------------------------------------------------------------------------

 Date   : 2026/11/26
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _CAMERA_H_
#define _CAMERA_H_

#include "ECS/ECSProcessExecution.h"
#include <cstddef>
#include <cstdint>
#include <array>

#include "Serialize/SerializeFields.h"
#include "Utility/Include/Math/MathCommon.h"
#include "Utility/Include/Math/Matrix4x4_SIMD.h"
#include "Utility/Include/Math/Quaternion.h"
#include "Utility/Include/Math/Vector4.h"

namespace Hestia
{
    class Entity;
    struct TransformCache;
#if HESTIA_EDITOR
    class InspectorBuilder;
    class InspectorLayout;
#endif

    /// @brief ビューのクリア色にSceneの空を重ねるか指定する
    enum class CameraClearMode : std::uint8_t
    {
        ClearColor = 0,
        Sky = 1,
    };

    /// @brief 描画と影が共有する左手系の投影設定
    struct CameraProjection
    {
        enum class Type : std::uint8_t { Perspective, Orthographic };

        Type m_type = Type::Perspective;
        float m_fovY = 0.8f;            // ラジアン
        float m_aspect = 1.777777777f;  // 16:9
        float m_nearZ = 0.2f;
        float m_farZ = 1000.0f;
        float m_orthographicHeight = 2.0f;

        /// @brief 投影範囲とアスペクト比が有効かを判定する
        bool IsValid() const;
        /// @brief 指定された投影設定から描画用の行列を生成する
        /// @pre IsValid() が true
        Matrix4x4_SIMD ToMatrix() const;
    };

    /// @brief CPU の描画処理へ渡すカメラの姿勢、投影・影設定、描画用行列
    struct CameraConstants
    {
        Matrix4x4_SIMD m_view = Matrix4x4_SIMD::Identity();
        Matrix4x4_SIMD m_projection = Matrix4x4_SIMD::Identity();
        Vector3 m_position{};
        Quaternion m_rotation;
        CameraProjection m_frustum{ .m_type = CameraProjection::Type::Orthographic,
            .m_aspect = 1.0f, .m_nearZ = 0.0f, .m_farZ = 1.0f };
        float m_shadowDistance = 50.0f;
        std::uint32_t m_cascadeCount = 1;
        std::array<float, 4> m_cascadeEndFractions{ 1.0f }; // 影の描画区間内での各カスケードの終端

        /// @brief 同じワールド姿勢と投影設定から描画用の行列を用意する
        /// @pre rotation は単位 Quaternion、projection は有効
        /// @param shadowDistance 影を描く最大距離。0以下は影を無効にする
        static CameraConstants FromPose(const Vector3& position, const Quaternion& rotation,
            const CameraProjection& projection, float shadowDistance = 50.0f,
            std::uint32_t cascadeCount = 1, const Vector4& cascadeSplits = Vector4{ 0.25f, 0.25f, 0.25f, 0.25f });
    };

    /// @brief ゲームカメラの透視投影と背景の設定を保持する
    struct CameraComponent
    {
        float m_fov = CameraProjection{}.m_fovY / Math::DEG2RAD;
        float m_nearZ = CameraProjection{}.m_nearZ;
        float m_farZ = CameraProjection{}.m_farZ;
        float m_shadowDistance = 50.0f;
        std::uint32_t m_cascadeCount = 1;
        Vector4 m_cascadeSplits{ 0.25f, 0.25f, 0.25f, 0.25f };
        CameraClearMode m_clearMode = CameraClearMode::ClearColor;

        SERIALIZE_FIELDS(
            ("clearMode", &CameraComponent::GetClearMode, &CameraComponent::SetClearMode)
            ("fov", &CameraComponent::m_fov)
            ("nearZ", &CameraComponent::m_nearZ)
            ("farZ", &CameraComponent::m_farZ)
            ("shadowDistance", &CameraComponent::m_shadowDistance)
            ("cascadeCount", &CameraComponent::m_cascadeCount)
            ("cascadeSplits", &CameraComponent::m_cascadeSplits)
        )

        /// @brief 背景モードを保存・編集用の整数で取得する
        static std::int32_t GetClearMode(EntityHandle entity);
        /// @brief 有効な背景モードを設定する
        static bool SetClearMode(EntityHandle entity, const std::int32_t& mode);
    };

    class CameraProcess
    {
    public:
        /// @brief Transform 更新後に有効な Camera の視点とクリアモードを Graphics へ渡す
        static void Run(std::size_t count, const Entity* entities,
            Read<TransformCache> transforms, Write<CameraComponent> cameras);

#if HESTIA_EDITOR
        /// @brief 投影、背景、影の設定を編集する Inspector を定義する
        static InspectorLayout BuildInspector(InspectorBuilder builder);
#endif
    };
}

#endif // _CAMERA_H_
