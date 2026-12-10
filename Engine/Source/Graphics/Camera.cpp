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
#include <algorithm>
#include <cmath>

#if HESTIA_EDITOR
#include "Editor/InspectorBuilder.h"
#endif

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
        const CameraProjection& projection, float shadowDistance, std::uint32_t cascadeCount,
        const Vector4& cascadeSplits)
    {
        // 回転からカメラの軸を作り、ワールドの拡縮を View へ持ち込まない
        const auto view = Matrix4x4_SIMD::LookToLH(Vector3_SIMD::Load(position),
            Vector3_SIMD::Load(rotation.Forward()), Vector3_SIMD::Load(rotation.Up()));
        CameraConstants constants{ view, projection.ToMatrix(), position, rotation, projection, shadowDistance };

        // カスケード数と重みを境界で制限し、設定した数を超える値は描画に使わない
        constants.m_cascadeCount = std::clamp(cascadeCount, 1u, 4u);
        const std::array<float, 4> weights{ cascadeSplits.x, cascadeSplits.y, cascadeSplits.z, cascadeSplits.w };
        float total = 0.0f;
        bool validWeights = true;
        for (std::size_t index = 0; index < constants.m_cascadeCount; ++index)
        {
            validWeights &= std::isfinite(weights[index]) && weights[index] > 0.0f;
            total += weights[index];
        }
        validWeights &= std::isfinite(total);
        if (!validWeights)
            total = static_cast<float>(constants.m_cascadeCount);

        // 別の視錐台にも同じ分割を適用できるよう、区間長の累積比を保持する
        float cumulative = 0.0f;
        for (std::size_t index = 0; index < constants.m_cascadeCount; ++index)
        {
            const float weight = validWeights ? weights[index] : 1.0f;
            cumulative += total > 0.0f ? weight / total : 1.0f / constants.m_cascadeCount;
            constants.m_cascadeEndFractions[index] = index + 1 == constants.m_cascadeCount ? 1.0f : cumulative;
        }
        return constants;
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

#if HESTIA_EDITOR
    InspectorLayout CameraProcess::BuildInspector(InspectorBuilder builder)
    {
        static constexpr const char* clearModes[]{ "Clear Color", "Sky" };

        builder.Property<std::int32_t>("Clear Mode")
            .Getter(&CameraComponent::GetClearMode)
            .Setter(&CameraComponent::SetClearMode)
            .Custom(&InspectorUI::ComboInt32, InspectorUI::ComboContext{ clearModes })
            .Property<&CameraComponent::m_fov>("Field of View")
            .Property<&CameraComponent::m_nearZ>("Near Clip")
            .Property<&CameraComponent::m_farZ>("Far Clip")
            .Header("Shadow")
            .Property<&CameraComponent::m_cascadeCount>("Cascade Count")
            .Slider(1u, 4u)
            .Property<&CameraComponent::m_shadowDistance>("Shadow Distance")
            .DragSpeed(0.1f)
            .Property<&CameraComponent::m_cascadeSplits>("Cascade Splits");
        return builder.Build();
    }
#endif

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

            // 不正な距離はカメラ描画を止めず、ビューの影だけ無効にする
            const float shadowDistance = std::isfinite(camera.m_shadowDistance) && camera.m_shadowDistance > 0.0f
                ? camera.m_shadowDistance : 0.0f;

            // ワールドの位置と回転を描画と影の計算へ渡す
            const auto& world = transforms[index].m_worldMatrix;
            const Vector3 position{ world[3][0], world[3][1], world[3][2] };
            const auto rotation = TransformAPIImpl::GetWorldRotation(entity.GetHandle());
            GraphicsSystem::SetGameCamera(CameraConstants::FromPose(position, rotation, projection, shadowDistance,
                camera.m_cascadeCount, camera.m_cascadeSplits),
                camera.m_clearMode);
        }
    }
}
