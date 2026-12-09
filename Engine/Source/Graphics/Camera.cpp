/*=============================================================================

 File   : Camera.cpp
 Desc   : Transform の姿勢から描画用の View を更新する。

------------------------------------------------------------------------------

 Date   : 2026/11/26
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Graphics/Camera.h"

#include "ECS/ECSSystem.h"
#include "Graphics/GraphicsSystem.h"
#include "Transform/TransformData.h"
#include "Utility/Include/Math/H_SIMDMath.h"
#include <cmath>

namespace Hestia
{
    bool CameraProjection::IsValid() const
    {
        if (!std::isfinite(m_aspect) || m_aspect <= 0.0f ||
            !std::isfinite(m_nearZ) || !std::isfinite(m_farZ) || m_nearZ >= m_farZ)
            return false;

        // 正射影の Near はカメラ原点より手前でもよい
        if (m_type == Type::Orthographic)
            return std::isfinite(m_orthographicHeight * m_aspect) && m_orthographicHeight > 0.0f;
        return m_nearZ > 0.0f && m_fovY > 0.0f && m_fovY < Math::PI;
    }

    Matrix4x4_SIMD CameraProjection::ToMatrix() const
    {
        if (m_type == Type::Perspective)
            return Matrix4x4_SIMD::PerspectiveFovLH(m_fovY, m_aspect, m_nearZ, m_farZ);

        // 縦幅を維持し、横幅を描画先のアスペクト比に合わせる
        const float halfHeight = m_orthographicHeight * 0.5f;
        const float halfWidth = halfHeight * m_aspect;
        return Matrix4x4_SIMD::OrthographicOffCenterLH(-halfWidth, halfWidth, -halfHeight, halfHeight,
            m_nearZ, m_farZ);
    }

    CameraConstants CameraConstants::FromPose(const Vector3& position, const Quaternion& rotation,
        const CameraProjection& projection)
    {
        // 回転からカメラの軸を作り、ワールドの拡縮を View へ持ち込まない
        const auto view = Matrix4x4_SIMD::LookToLH(Vector3_SIMD::Load(position),
            Vector3_SIMD::Load(rotation.Forward()), Vector3_SIMD::Load(rotation.Up()));
        return { view, projection.ToMatrix(), position, rotation, projection };
    }

    std::int32_t CameraComponent::GetClearMode(EntityHandle entity)
    {
        const auto* camera = ECSSystem::GetComponent<const CameraComponent>(entity);
        return static_cast<std::int32_t>(camera ? camera->m_clearMode : CameraClearMode::ClearColor);
    }

    bool CameraComponent::SetClearMode(EntityHandle entity, const std::int32_t& mode)
    {
        auto* camera = ECSSystem::GetComponent<CameraComponent>(entity);
        if (camera == nullptr ||
            (mode != static_cast<std::int32_t>(CameraClearMode::ClearColor) &&
                mode != static_cast<std::int32_t>(CameraClearMode::Sky)))
            return false;

        // 保存値とInspector入力は列挙値が有効な場合だけ反映する
        camera->m_clearMode = static_cast<CameraClearMode>(mode);
        return true;
    }

    void CameraProcess::Run(std::size_t count, const Entity* entities,
        const TransformCache* transforms, CameraComponent* cameras)
    {
        for (std::size_t index = 0; index < count; ++index)
        {
            const auto& entity = entities[index];
            if (!entity.IsActive())
                continue;

            // 保存した度数を描画と影で共有するラジアンへ変換し、無効な提出を飛ばす
            const auto& camera = cameras[index];
            const CameraProjection projection
            {
                .m_fovY = camera.m_fov * Math::DEG2RAD,
                .m_nearZ = camera.m_nearZ,
                .m_farZ = camera.m_farZ
            };
            if (!projection.IsValid())
                continue;

            // ワールドの位置と回転を描画と影の計算へ渡す
            const auto& world = transforms[index].m_worldMatrix;
            const Vector3 position{ world[3][0], world[3][1], world[3][2] };
            const auto rotation = TransformAPIImpl::GetWorldRotation(entity.GetHandle());
            GraphicsSystem::SetGameCamera(CameraConstants::FromPose(position, rotation, projection),
                camera.m_clearMode);
        }
    }
}
