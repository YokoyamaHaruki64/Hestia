/*=============================================================================

 File   : DirectionalLightInspector.cpp
 Desc   : DirectionalLight の Inspector の定義を定義する。

------------------------------------------------------------------------------

 Date   : 2026/12/20
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "ECSProcess/Rendering/DirectionalLightProcess.h"

#include "API/ECSProcess/TransformAPI.h"
#include "ECS/Entity.h"
#include "Graphics/GraphicsSystem.h"
#include "ECSComponents/Transform/TransformData.h"
#include "ECS/Component.h"
#include "ECS/ECSSystem.h"
#include <algorithm>
#include "Editor/InspectorBuilder.h"

namespace Hestia
{
    InspectorLayout DirectionalLightProcess::BuildInspector(InspectorBuilder builder)
    {
        builder
            .Property<&DirectionalLight::color>("Color").ColorRGB()
            .Property<&DirectionalLight::intensity>("Intensity");
        return builder.Build();
    }
}
