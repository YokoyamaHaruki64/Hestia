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
#if HESTIA_PROFILE_COUNTERS
#include "ECS/Component.h"
#endif
#include "Transform/TransformData.h"
#include "Utility/Include/Math/H_SIMDMath.h"
#include <algorithm>
#include <cmath>
#include <span>

#if HESTIA_EDITOR
#include "Editor/InspectorBuilder.h"
#endif

namespace Hestia
{
    namespace
    {
        // 描画と Inspector で有効区間の重みと無効値の扱いを揃える
        float NormalizeCascadeWeights(std::span<float> weights)
        {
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

            if (!std::isfinite(total) || total == 0.0f)
            {
                std::ranges::fill(weights, 1.0f / static_cast<float>(weights.size()));
                return 0.0f;
            }

            for (auto& weight : weights)
                weight /= total;
            return total;
        }

#if HESTIA_EDITOR
        struct CascadeSplitContext
        {
            std::uint32_t m_count = 1;
            float m_minimum = 0.0f;
            float m_maximum = 0.0f;
        };

        void UpdateCascadeSplitContext(EntityHandle entity, void* ctx)
        {
            // 全項目を現在の Camera から読み、距離の目盛りを Shadow Map の深度範囲に合わせる
            const auto& camera = *ECSSystem::GetComponent<const CameraComponent>(entity);
            auto& context = *static_cast<CascadeSplitContext*>(ctx);
            context.m_count = std::clamp(camera.m_cascadeCount, 1u, 4u);
            context.m_minimum = camera.m_nearZ;
            context.m_maximum = std::isfinite(camera.m_shadowDistance) && camera.m_shadowDistance > 0.0f
                ? std::min(camera.m_farZ, camera.m_shadowDistance) : camera.m_nearZ;
        }

        InspectorEditState DrawCascadeSplits(const char* name, Vector4& value, void* ctx, InspectorItemFlags flags)
        {
            // 有効な区間のコピーを正規化し、共通の Split に渡す
            const auto& context = *static_cast<const CascadeSplitContext*>(ctx);
            std::array weights{ value.x, value.y, value.z, value.w };
            auto activeWeights = std::span{ weights }.first(context.m_count);
            const float total = NormalizeCascadeWeights(activeWeights);
            const auto before = weights;
            const auto edit = InspectorUI::Split(name, activeWeights, context.m_minimum, context.m_maximum, "m", flags, "Cascade");
            if (!edit.m_changed)
                return edit;

            // 元の合計に戻し、非表示の成分や動かしていない有効区間の保存値を保つ
            const std::array members{ &value.x, &value.y, &value.z, &value.w };
            for (std::size_t index = 0; index < activeWeights.size(); ++index)
            {
                if (total == 0.0f)
                    *members[index] = weights[index];
                else if (weights[index] != before[index])
                    *members[index] = weights[index] * total;
            }
            return edit;
        }
#endif
    }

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
        std::array weights{ cascadeSplits.x, cascadeSplits.y, cascadeSplits.z, cascadeSplits.w };
        const auto activeWeights = std::span{ weights }.first(constants.m_cascadeCount);
        NormalizeCascadeWeights(activeWeights);

        // 別の視錐台にも同じ分割を適用できるよう、区間長の累積比を保持する
        float cumulative = 0.0f;
        for (std::size_t index = 0; index < activeWeights.size(); ++index)
        {
            cumulative += activeWeights[index];
            constants.m_cascadeEndFractions[index] = index + 1 == activeWeights.size() ? 1.0f : cumulative;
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

        builder
            .Property<std::int32_t>("Clear Mode")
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
            .Property<&CameraComponent::m_cascadeSplits>("Cascade Splits")
                .Custom(&DrawCascadeSplits, CascadeSplitContext{}, &UpdateCascadeSplitContext);
        return builder.Build();
    }
#endif

    void CameraProcess::Run(std::size_t count, const Entity* entities,
        Read<TransformCache> transforms, Write<CameraComponent> cameras)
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
            const auto constants = CameraConstants::FromPose(position, rotation, projection, shadowDistance,
                camera.m_cascadeCount, camera.m_cascadeSplits);
#if HESTIA_PROFILE_COUNTERS
            const auto* name = ECSSystem::GetComponent<const Name>(entity.GetHandle());
            GraphicsSystem::SetGameCamera(constants, camera.m_clearMode,
                name && !name->m_value.empty() ? std::string_view(name->m_value) : "Camera");
#else
            GraphicsSystem::SetGameCamera(constants, camera.m_clearMode);
#endif
        }
    }
}
