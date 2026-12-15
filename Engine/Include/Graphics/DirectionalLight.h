/*=============================================================================

 File   : DirectionalLight.h
 Desc   : 平行光の Component と描画情報を提出する Process を定義する

------------------------------------------------------------------------------

 Date   : 2026/12/09
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _DIRECTIONAL_LIGHT_H_
#define _DIRECTIONAL_LIGHT_H_

#include "ECS/ECSProcessExecution.h"
#include "Serialize/SerializeFields.h"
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
        Vector3 m_color{ 1.0f, 1.0f, 1.0f };
        float m_intensity = 2.5f;

        SERIALIZE_FIELDS(
            ("color", &DirectionalLight::m_color)
            ("intensity", &DirectionalLight::m_intensity)
        )
    };

    class DirectionalLightProcess
    {
    public:
        /// @brief Transform 更新後の有効な平行光を Graphics へ提出する
        static void Run(std::size_t count, const Entity* entities,
            Read<TransformCache> transforms, Read<DirectionalLight> lights);

#if HESTIA_EDITOR
        /// @brief 光の色と強度を編集する Inspector を定義する
        static InspectorLayout BuildInspector(InspectorBuilder builder);
#endif
    };
}

#endif // _DIRECTIONAL_LIGHT_H_
