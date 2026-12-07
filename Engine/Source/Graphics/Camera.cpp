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

namespace Hestia
{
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
                mode != static_cast<std::int32_t>(CameraClearMode::SkyTexture)))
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

            // World の位置と Quaternion の回転から拡縮を含まないカメラ姿勢を得る
            const auto& world = transforms[index].m_worldMatrix;
            const Vector3_SIMD eye(world[3][0], world[3][1], world[3][2]);
            const auto rotation = TransformAPIImpl::GetWorldRotation(entity.GetHandle());
            const auto up = Vector3_SIMD::Load(rotation.Up());
            const auto forward = Vector3_SIMD::Load(rotation.Forward());

            // 視点とモードを同じCameraから採り、このフレームの描画へ渡す
            auto& camera = cameras[index];
            camera.m_view = Matrix4x4_SIMD::LookToLH(eye, forward, up);
            GraphicsSystem::SetView(camera.m_view, Vector3(world[3][0], world[3][1], world[3][2]));
            GraphicsSystem::SetProj(camera.m_proj);
            GraphicsSystem::SetCameraClearMode(camera.m_clearMode);
        }
    }
}
