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
        // 戻り値は正規化前の合計。無効な重みを含み均等割りにした場合は 0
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

#if HESTIA_EDITOR
        // Inspector の Cascade Split 欄が描画のたびに参照する Camera の現在値
        struct CascadeSplitContext
        {
            std::uint32_t count = 1;                    // 1〜4 に丸めた有効なカスケード数
            float minimum = 0.0f;                       // 目盛りの始点となるカメラからの距離（Near）
            float maximum = 0.0f;                       // 目盛りの終点となる距離（影の描画距離と Far の小さい方）
        };

        // Inspector の描画前に、編集対象の Camera から CascadeSplitContext を更新する
        void UpdateCascadeSplitContext(EntityHandle entity, void* ctx)
        {
            // 全項目を現在の Camera から読み、距離の目盛りを Shadow Map の深度範囲に合わせる
            const auto& camera = *ECSSystem::GetComponent<const CameraComponent>(entity);
            auto& context = *static_cast<CascadeSplitContext*>(ctx);
            context.count = std::clamp(camera.cascadeCount, 1u, 4u);
            context.minimum = camera.nearZ;
            context.maximum = std::isfinite(camera.shadowDistance) && camera.shadowDistance > 0.0f
                ? std::min(camera.farZ, camera.shadowDistance) : camera.nearZ;
        }

        // 有効なカスケード分の重みを距離の区間として編集する Inspector 欄を描く
        InspectorEditState DrawCascadeSplits(const char* name, Vector4& value, void* ctx, InspectorItemFlags flags)
        {
            // 有効な区間のコピーを正規化し、共通の Split に渡す
            const auto& context = *static_cast<const CascadeSplitContext*>(ctx);
            std::array weights{ value.x, value.y, value.z, value.w };
            auto activeWeights = std::span{ weights }.first(context.count);
            const float total = NormalizeCascadeWeights(activeWeights);
            const auto before = weights;
            const auto edit = InspectorUI::Split(name, activeWeights, context.minimum, context.maximum, "m", flags, "Cascade");
            if (!edit.changed)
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

    std::int32_t CameraComponent::GetClearMode(EntityHandle entity)
    {
        const auto* camera = ECSSystem::GetComponent<const CameraComponent>(entity);
        return static_cast<std::int32_t>(camera ? camera->clearMode : CameraClearMode::ClearColor);
    }

    bool CameraComponent::SetClearMode(EntityHandle entity, const std::int32_t& mode)
    {
        auto* camera = ECSSystem::GetComponent<CameraComponent>(entity);
        if (camera == nullptr ||
            (mode != static_cast<std::int32_t>(CameraClearMode::ClearColor) &&
                mode != static_cast<std::int32_t>(CameraClearMode::Sky)))
            return false;

        // 保存値とInspector入力は列挙値が有効な場合だけ反映する
        camera->clearMode = static_cast<CameraClearMode>(mode);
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
            .Property<&CameraComponent::fov>("Field of View")
            .Property<&CameraComponent::nearZ>("Near Clip")
            .Property<&CameraComponent::farZ>("Far Clip")
            .Header("Shadow")
            .Property<&CameraComponent::cascadeCount>("Cascade Count")
                .Slider(1u, 4u)
            .Property<&CameraComponent::shadowDistance>("Shadow Distance")
                .DragSpeed(0.1f)
            .Property<&CameraComponent::cascadeSplits>("Cascade Splits")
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
                .fovY = camera.fov * Math::DEG2RAD,
                .nearZ = camera.nearZ,
                .farZ = camera.farZ
            };
            if (!projection.IsValid())
                continue;

            // 不正な距離はカメラ描画を止めず、ビューの影だけ無効にする
            const float shadowDistance = std::isfinite(camera.shadowDistance) && camera.shadowDistance > 0.0f
                ? camera.shadowDistance : 0.0f;

            // ワールドの位置と回転を描画と影の計算へ渡す
            const auto& world = transforms[index].worldMatrix;
            const Vector3 position{ world[3][0], world[3][1], world[3][2] };
            const auto rotation = TransformAPIImpl::GetWorldRotation(entity.GetHandle());
            const auto constants = CameraConstants::FromPose(position, rotation, projection, shadowDistance,
                camera.cascadeCount, camera.cascadeSplits);
#if HESTIA_PROFILE_COUNTERS
            const auto* name = ECSSystem::GetComponent<const Name>(entity.GetHandle());
            GraphicsSystem::SetGameCamera(constants, camera.clearMode,
                name && !name->value.empty() ? std::string_view(name->value) : "Camera");
#else
            GraphicsSystem::SetGameCamera(constants, camera.clearMode);
#endif
        }
    }
}
