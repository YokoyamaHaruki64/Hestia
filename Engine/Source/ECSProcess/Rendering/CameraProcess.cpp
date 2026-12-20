/*=============================================================================

 File   : CameraProcess.cpp
 Desc   : ゲームカメラの視点とクリアモードを Graphics へ渡し、Inspector を定義する。

------------------------------------------------------------------------------

 Date   : 2026/12/20
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "ECSProcess/Rendering/CameraProcess.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <span>

#include "ECS/Component.h"
#include "ECS/ECSSystem.h"
#include "ECSComponents/Transform/TransformData.h"
#include "Graphics/GraphicsSystem.h"
#include "Utility/Include/Math/H_SIMDMath.h"

#if HESTIA_EDITOR
#include "Editor/InspectorBuilder.h"
#endif

namespace Hestia
{
#if HESTIA_EDITOR
    namespace
    {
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
            const auto& camera = *ECSSystem::GetComponent<const Camera>(entity);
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
    }
#endif

    std::int32_t Camera::GetClearMode(EntityHandle entity)
    {
        const auto* camera = ECSSystem::GetComponent<const Camera>(entity);
        return static_cast<std::int32_t>(camera ? camera->clearMode : CameraClearMode::ClearColor);
    }

    bool Camera::SetClearMode(EntityHandle entity, const std::int32_t& mode)
    {
        auto* camera = ECSSystem::GetComponent<Camera>(entity);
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
                .Getter(&Camera::GetClearMode)
                .Setter(&Camera::SetClearMode)
                .Custom(&InspectorUI::ComboInt32, InspectorUI::ComboContext{ clearModes })
            .Property<&Camera::fov>("Field of View")
            .Property<&Camera::nearZ>("Near Clip")
            .Property<&Camera::farZ>("Far Clip")
            .Header("Shadow")
            .Property<&Camera::cascadeCount>("Cascade Count")
                .Slider(1u, 4u)
            .Property<&Camera::shadowDistance>("Shadow Distance")
                .DragSpeed(0.1f)
            .Property<&Camera::cascadeSplits>("Cascade Splits")
                .Custom(&DrawCascadeSplits, CascadeSplitContext{}, &UpdateCascadeSplitContext);
        return builder.Build();
    }
#endif

    void CameraProcess::Run(std::size_t count, const Entity* entities,
        Read<TransformCache> transforms, Write<Camera> cameras)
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
            const auto rotation = TransformProcess::GetWorldRotation(entity.GetHandle());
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