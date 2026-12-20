/*=============================================================================

 File   : Camera.cpp
 Desc   : Transform の姿勢から描画用の View を更新する。

------------------------------------------------------------------------------

 Date   : 2026/11/26
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Graphics/Camera.h"

#include "Utility/Include/Math/H_SIMDMath.h"
#include <algorithm>
#include <cmath>
#include <span>

namespace Hestia
{
    bool CameraProjection::IsValid() const
    {
        if (!std::isfinite(aspect) || aspect <= 0.0f ||
            !std::isfinite(nearZ) || !std::isfinite(farZ) || nearZ >= farZ)
            return false;

        // 正射影の Near はカメラ原点より手前でもよい
        if (type == Type::Orthographic)
            return std::isfinite(orthographicHeight * aspect) && orthographicHeight > 0.0f;
        return nearZ > 0.0f && fovY > 0.0f && fovY < Math::PI;
    }

    Matrix4x4_SIMD CameraProjection::ToMatrix() const
    {
        if (type == Type::Perspective)
            return Matrix4x4_SIMD::PerspectiveFovLH(fovY, aspect, nearZ, farZ);

        // 縦幅を維持し、横幅を描画先のアスペクト比に合わせる
        const float halfHeight = orthographicHeight * 0.5f;
        const float halfWidth = halfHeight * aspect;
        return Matrix4x4_SIMD::OrthographicOffCenterLH(-halfWidth, halfWidth, -halfHeight, halfHeight,
            nearZ, farZ);
    }

    CameraConstants CameraConstants::FromPose(const Vector3& position, const Quaternion& rotation,
        const CameraProjection& projection, float shadowDistance, std::uint32_t cascadeCount,
        const Vector4& cascadeSplits)
    {
        // 回転からカメラの軸を作り、ワールドの拡縮を View へ持ち込まない
        const auto view = Matrix4x4_SIMD::LookToLH(Vector3_SIMD::Load(position),
            Vector3_SIMD::Load(rotation.Forward()), Vector3_SIMD::Load(rotation.Up()));
        CameraConstants constants{ view, projection.ToMatrix(), position, rotation, projection, shadowDistance };

        // カスケード数と重みを境界で制限し、設定した数を超える値は描画に使わない
        constants.cascadeCount = std::clamp(cascadeCount, 1u, 4u);
        std::array weights{ cascadeSplits.x, cascadeSplits.y, cascadeSplits.z, cascadeSplits.w };
        const auto activeWeights = std::span{ weights }.first(constants.cascadeCount);
        NormalizeCascadeWeights(activeWeights);

        // 別の視錐台にも同じ分割を適用できるよう、区間長の累積比を保持する
        float cumulative = 0.0f;
        for (std::size_t index = 0; index < activeWeights.size(); ++index)
        {
            cumulative += activeWeights[index];
            constants.cascadeEndFractions[index] = index + 1 == activeWeights.size() ? 1.0f : cumulative;
        }
        return constants;
    }

    float NormalizeCascadeWeights(std::span<float> weights)
    {
        // 非有限・0 以下の重みが 1 つでもあれば全体を無効として扱う
        float total = 0.0f;
        for (const float weight : weights)
        {
            if (!std::isfinite(weight) || weight <= 0.0f)
            {
                total = 0.0f;
                break;
            }
            total += weight;
        }

        // 無効または合計が溢れた場合は均等割りへ戻す
        if (!std::isfinite(total) || total == 0.0f)
        {
            std::ranges::fill(weights, 1.0f / static_cast<float>(weights.size()));
            return 0.0f;
        }

        for (auto& weight : weights)
            weight /= total;
        return total;
    }
}
