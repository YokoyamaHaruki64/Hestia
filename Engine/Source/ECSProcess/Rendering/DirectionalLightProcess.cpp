/*=============================================================================

 File   : DirectionalLight.cpp
 Desc   : 平行光の姿勢と照明設定をフレームの描画へ渡す

------------------------------------------------------------------------------

 Date   : 2026/12/09
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "ECSProcess/Rendering/DirectionalLightProcess.h"

#include "API/ECSProcess/TransformAPI.h"
#include "ECS/Entity.h"
#include "Graphics/GraphicsSystem.h"
#include "ECSComponents/Transform/TransformData.h"
#if HESTIA_PROFILE_COUNTERS
#include "ECS/Component.h"
#include "ECS/ECSSystem.h"
#endif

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
            .Property<&DirectionalLight::color>("Color").ColorRGB()
            .Property<&DirectionalLight::intensity>("Intensity");
        return builder.Build();
    }
#endif

    void DirectionalLightProcess::Run(std::size_t count, const Entity* entities,
        Read<TransformCache>, Read<DirectionalLight> lights)
    {
        for (std::size_t index = 0; index < count; ++index)
        {
            const auto& entity = entities[index];
            if (!entity.IsActive())
                continue;

            // 親の回転を含む光の進行方向と、非負の光量を提出する
            const auto direction = TransformProcess::GetWorldRotation(entity.GetHandle()).Forward();
            const auto& [color, intensity] = lights[index];
            DirectionalLightData submission{ direction,
                { std::max(0.0f, color.x), std::max(0.0f, color.y), std::max(0.0f, color.z) },
                std::max(0.0f, intensity) };
#if HESTIA_PROFILE_COUNTERS
            const auto* name = ECSSystem::GetComponent<const Name>(entity.GetHandle());
            submission.name = name && !name->value.empty() ? name->value : "DirectionalLight";
#endif
            // 平行光は 1 つだけ扱うため、最初の有効な Entity で打ち切る
            GraphicsSystem::SubmitDirectionalLight(submission);
            return;
        }
    }
}
