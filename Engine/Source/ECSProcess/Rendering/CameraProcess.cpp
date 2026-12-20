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
#include <format>
#include <span>

#include "Asset/AssetSystem.h"
#include "ECS/Component.h"
#include "ECS/ECSSystem.h"
#include "ECSComponents/Transform/TransformData.h"
#include "Graphics/GraphicsSystem.h"
#include "Utility/Include/Math/H_SIMDMath.h"

namespace Hestia
{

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
                mode != static_cast<std::int32_t>(CameraClearMode::Material)))
            return false;

        // 保存値とInspector入力は列挙値が有効な場合だけ反映する
        camera->clearMode = static_cast<CameraClearMode>(mode);
        return true;
    }

    AssetGuid Camera::GetBackgroundMaterial(EntityHandle entity)
    {
        const auto* camera = ECSSystem::GetComponent<const Camera>(entity);
        return camera && camera->backgroundMaterial
            ? AssetSystem::GetReference(camera->backgroundMaterial->GetHandle()) : AssetGuid{};
    }

    bool Camera::SetBackgroundMaterial(EntityHandle entity, const AssetGuid& ref)
    {
        auto* camera = ECSSystem::GetComponent<Camera>(entity);
        if (camera == nullptr)
            return false;

        // 解決できなかった参照は記録して既定の空に戻し、Scene の読み込みは続ける
        const auto* material = ref ? AssetSystem::Get(AssetSystem::Load<Material>(ref)) : nullptr;
        if (ref && !material)
            Logger::Error(std::format("Missing background Material '{}' on Entity {}", AssetMetadata::FormatGuid(ref), entity.index));
        camera->backgroundMaterial = material;
        return true;
    }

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

            // 背景を描くモードでだけ背景 Material を解決する。未設定は組み込みの空
            const Material* background = nullptr;
            if (camera.clearMode == CameraClearMode::Material)
                background = camera.backgroundMaterial ? camera.backgroundMaterial
                    : AssetSystem::Get(AssetSystem::Load<Material>("Materials/Default_Sky.material"));
#if HESTIA_PROFILE_COUNTERS
            const auto* name = ECSSystem::GetComponent<const Name>(entity.GetHandle());
            GraphicsSystem::SetGameCamera(constants, camera.clearMode, background,
                name && !name->value.empty() ? std::string_view(name->value) : "Camera");
#else
            GraphicsSystem::SetGameCamera(constants, camera.clearMode, background);
#endif
        }
    }
}