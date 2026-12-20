/*=============================================================================

 File   : Camera.h
 Desc   : 描画が使うカメラの投影設定と定数の型を定義する。

------------------------------------------------------------------------------

 Date   : 2026/11/26
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _CAMERA_H_
#define _CAMERA_H_

#include <cstddef>
#include <cstdint>
#include <array>
#include <span>

#include "Utility/Include/Math/MathCommon.h"
#include "Utility/Include/Math/Matrix4x4_SIMD.h"
#include "Utility/Include/Math/Quaternion.h"
#include "Utility/Include/Math/Vector4.h"

namespace Hestia
{

    /// @brief ビューをクリア色のままにするか、カメラの背景 Material を描くか指定する
    enum class CameraClearMode : std::uint8_t
    {
        ClearColor = 0,
        Material = 1,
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

    /// @brief 有効なカスケードの重みを合計1へ正規化する。描画と Inspector で同じ扱いにする
    /// @return 正規化前の合計。非有限・0 以下の重みを含み均等割りにした場合は 0
    float NormalizeCascadeWeights(std::span<float> weights);

}

#endif // _CAMERA_H_
