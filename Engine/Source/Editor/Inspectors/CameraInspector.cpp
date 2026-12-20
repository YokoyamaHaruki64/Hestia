/*=============================================================================

 File   : CameraInspector.cpp
 Desc   : Camera の Inspector の定義と、カスケードの区間の編集欄を定義する。

------------------------------------------------------------------------------

 Date   : 2026/12/20
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "ECSProcess/Rendering/CameraProcess.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <span>
#include "Asset/AssetSystem.h"
#include "ECS/Component.h"
#include "ECS/ECSSystem.h"
#include "ECSComponents/Transform/TransformData.h"
#include "Graphics/GraphicsSystem.h"
#include "Utility/Include/Math/H_SIMDMath.h"
#include "Editor/InspectorBuilder.h"

namespace Hestia
{
    namespace
    {
        // 有効なカスケード分の重みを距離の区間として編集する Inspector 欄を描く
        InspectorEditState DrawCascadeSplits(EntityHandle entity, const char* name, Vector4& value, InspectorItemFlags flags)
        {
            // 描画のたびに現在の Camera から、有効な区間の数と距離の目盛り（Near から影の描画距離と Far の小さい方）を読む
            const auto& camera = *ECSSystem::GetComponent<const Camera>(entity);
            const std::uint32_t count = std::clamp(camera.cascadeCount, 1u, 4u);
            const float minimum = camera.nearZ;
            const float maximum = std::isfinite(camera.shadowDistance) && camera.shadowDistance > 0.0f
                ? std::min(camera.farZ, camera.shadowDistance) : camera.nearZ;

            // 有効な区間のコピーを正規化し、共通の Split に渡す
            std::array weights{ value.x, value.y, value.z, value.w };
            auto activeWeights = std::span{ weights }.first(count);
            const float total = NormalizeCascadeWeights(activeWeights);
            const auto before = weights;
            const auto edit = InspectorUI::Split(name, activeWeights, minimum, maximum, "m", flags, "Cascade");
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

    InspectorLayout CameraProcess::BuildInspector(InspectorBuilder builder)
    {
        static constexpr const char* clearModes[]{ "Clear Color", "Material" };

        builder
            .Property<std::int32_t>("Clear Mode")
                .Getter(&Camera::GetClearMode)
                .Setter(&Camera::SetClearMode)
                .Combo(clearModes)
            .Property<AssetGuid>("Background Material")
                .Getter(&Camera::GetBackgroundMaterial)
                .Setter(&Camera::SetBackgroundMaterial)
                .DropAsset(AssetType::Material)
            .Property<&Camera::fov>("Field of View")
            .Property<&Camera::nearZ>("Near Clip")
            .Property<&Camera::farZ>("Far Clip")
            .Header("Shadow")
            .Property<&Camera::cascadeCount>("Cascade Count")
                .Slider(1u, 4u)
            .Property<&Camera::shadowDistance>("Shadow Distance")
                .Drag(0.1f)
            .Property<&Camera::cascadeSplits>("Cascade Splits")
                .Custom(&DrawCascadeSplits);
        return builder.Build();
    }
}
