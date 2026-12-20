/*=============================================================================

 File   : DirectionalLight.h
 Desc   : 平行光の Component のデータを定義する

------------------------------------------------------------------------------

 Date   : 2026/12/09
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _DIRECTIONAL_LIGHT_H_
#define _DIRECTIONAL_LIGHT_H_

#include "Engine/Include/API/SerializeFields.h"
#include "Utility/Include/Math/Vector3.h"

namespace Hestia
{
    class Entity;
    struct TransformCache;
#if HESTIA_EDITOR
    class InspectorBuilder;
    class InspectorLayout;
#endif

    /// @brief World Rotation のローカル +Z へ光を当てる平行光
    struct DirectionalLight
    {
        Vector3 color{ 1.0f, 1.0f, 1.0f };
        float intensity = 2.5f;

        SERIALIZE_FIELDS(
            ("color", &DirectionalLight::color)
            ("intensity", &DirectionalLight::intensity)
        )
    };

}

#endif // _DIRECTIONAL_LIGHT_H_
