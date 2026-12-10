/*=============================================================================

 File   : DirectionalLight.cpp
 Desc   : 平行光の姿勢と照明設定をフレームの描画へ渡す

------------------------------------------------------------------------------

 Date   : 2026/12/09
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Graphics/DirectionalLight.h"

#include "API/ECSProcess/TransformAPI.h"
#include "ECS/Entity.h"
#include "Graphics/GraphicsSystem.h"
#include "Transform/TransformData.h"

#include <algorithm>

#if HESTIA_EDITOR
#include "Editor/InspectorBuilder.h"
#endif

namespace Hestia
{
#if HESTIA_EDITOR
    InspectorLayout DirectionalLightProcess::BuildInspector(InspectorBuilder builder)
    {
        builder
            .Property<&DirectionalLight::m_color>("Color").ColorRGB()
            .Property<&DirectionalLight::m_intensity>("Intensity");
        return builder.Build();
    }
#endif

    void DirectionalLightProcess::Run(std::size_t count, const Entity* entities,
        const TransformCache*, const DirectionalLight* lights)
    {
        for (std::size_t index = 0; index < count; ++index)
        {
            const auto& entity = entities[index];
            if (!entity.IsActive())
                continue;

            // 親の回転を含む光の進行方向と、非負の光量を提出する
            const auto direction = TransformAPIImpl::GetWorldRotation(entity.GetHandle()).Forward();
            const auto& [color, intensity] = lights[index];
            GraphicsSystem::SubmitDirectionalLight({ direction,
                { std::max(0.0f, color.x), std::max(0.0f, color.y), std::max(0.0f, color.z) },
                std::max(0.0f, intensity) });
            return;
        }
    }
}
