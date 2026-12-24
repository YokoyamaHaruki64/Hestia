/*=============================================================================

 File   : VolumeAPI.h
 Desc   : GameへVolumeの操作を公開する関数テーブル

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _VOLUME_API_H_
#define _VOLUME_API_H_

#include <cstdint>
#include <string_view>

#include "Engine/Include/API/EntityHandle.h"
#include "Engine/Include/API/MaterialPropertyValue.h"

namespace Hestia
{
    /// @brief EntityHandle で Volume を操作する関数テーブル
    /// @note 対象不在、一覧にない効果、宣言にない名前と型の違いは false を返す
    struct VolumeAPI
    {
        bool (*IsValid)(EntityHandle entity) noexcept;
        bool (*SetPriority)(EntityHandle entity, std::int32_t priority) noexcept;
        bool (*SetAmbient)(EntityHandle entity, const HDRColor& color) noexcept;
        bool (*SetEffectEnabled)(EntityHandle entity, std::string_view effect, bool enabled) noexcept;
        bool (*SetEffectProperty)(EntityHandle entity, std::string_view effect, std::string_view name, const MaterialPropertyValue& value);
        bool (*GetEffectProperty)(EntityHandle entity, std::string_view effect, std::string_view name, MaterialPropertyValue& value);
    };

#if defined(HESTIA_ENGINE_INTERNAL)
    /// @brief VolumeProcess の操作に結び付けたテーブルを作る
    VolumeAPI CreateVolumeAPI() noexcept;
#endif
}

#endif // _VOLUME_API_H_
