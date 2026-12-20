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

#include "Engine/Include/API/SerializeFields.h"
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

        Type type = Type::Perspective;
        float fovY = 0.8f;            // ラジアン
        float aspect = 1.777777777f;  // 16:9
        float nearZ = 0.2f;
        float farZ = 1000.0f;
        float orthographicHeight = 2.0f;  // 正射影の縦幅。横幅は aspect から求める

        /// @brief 投影範囲とアスペクト比が有効かを判定する
        bool IsValid() const;
        /// @brief 指定された投影設定から描画用の行列を生成する
        /// @pre IsValid() が true
        Matrix4x4_SIMD ToMatrix() const;
    };

    /// @brief CPU の描画処理へ渡すカメラの姿勢、投影・影設定、描画用行列
    struct CameraConstants
    {
        Matrix4x4_SIMD view = Matrix4x4_SIMD::Identity();
        Matrix4x4_SIMD projection = Matrix4x4_SIMD::Identity();
        Vector3 position{};
        Quaternion rotation;
        CameraProjection frustum{ .type = CameraProjection::Type::Orthographic,
            .aspect = 1.0f, .nearZ = 0.0f, .farZ = 1.0f };
        float shadowDistance = 50.0f;                   // 影を描く最大距離。0 以下は影なし
        std::uint32_t cascadeCount = 1;                 // FromPose で 1〜4 に丸めた値
        std::array<float, 4> cascadeEndFractions{ 1.0f }; // 影の描画区間内での各カスケードの終端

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
        float fov = CameraProjection{}.fovY / Math::DEG2RAD; // 縦の視野角（度）。CameraProjection はラジアン
        float nearZ = CameraProjection{}.nearZ;
        float farZ = CameraProjection{}.farZ;
        float shadowDistance = 50.0f;                   // 影を描く最大距離。0 以下は影なし
        std::uint32_t cascadeCount = 1;                 // 1〜4 に丸めて使う
        Vector4 cascadeSplits{ 0.25f, 0.25f, 0.25f, 0.25f }; // 有効なカスケード分だけを正規化する区間の重み
        CameraClearMode clearMode = CameraClearMode::ClearColor;

        SERIALIZE_FIELDS(
            ("clearMode", &CameraComponent::GetClearMode, &CameraComponent::SetClearMode)
            ("fov", &CameraComponent::fov)
            ("nearZ", &CameraComponent::nearZ)
            ("farZ", &CameraComponent::farZ)
            ("shadowDistance", &CameraComponent::shadowDistance)
            ("cascadeCount", &CameraComponent::cascadeCount)
            ("cascadeSplits", &CameraComponent::cascadeSplits)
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
