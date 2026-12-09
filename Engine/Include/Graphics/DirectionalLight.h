/*=============================================================================

 File   : DirectionalLight.h
 Desc   : 平行光の Component と描画情報を提出する Process を定義する

------------------------------------------------------------------------------

 Date   : 2026/12/09
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _DIRECTIONAL_LIGHT_H_
#define _DIRECTIONAL_LIGHT_H_

#include "Serialize/SerializeFields.h"
#include "Utility/Include/Math/Vector3.h"

namespace Hestia
{
    class Entity;
    struct TransformCache;

    /// @brief World Rotation のローカル +Z へ光を当てる平行光
    struct DirectionalLight
    {
        Vector3 m_color{ 1.0f, 1.0f, 1.0f };
        float m_intensity = 2.5f;
        float m_shadowDistance = 50.0f;

        SERIALIZE_FIELDS(
            ("color", &DirectionalLight::m_color, InspectorFieldMode::Editable)
            ("intensity", &DirectionalLight::m_intensity, InspectorFieldMode::Editable)
            ("shadowDistance", &DirectionalLight::m_shadowDistance, InspectorFieldMode::Editable)
        )
    };

    class DirectionalLightProcess
    {
    public:
        /// @brief Transform 更新後の有効な平行光を Graphics へ提出する
        static void Run(std::size_t count, const Entity* entities,
            const TransformCache* transforms, const DirectionalLight* lights);
    };
}

#endif // _DIRECTIONAL_LIGHT_H_
