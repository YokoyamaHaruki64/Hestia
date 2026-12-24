/*=============================================================================

 File   : VolumeAPI.cpp
 Desc   : GameへVolumeの操作を公開する関数テーブル

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "API/ECSProcess/VolumeAPI.h"

#include "ECSProcess/Rendering/VolumeProcess.h"

namespace Hestia
{
    VolumeAPI CreateVolumeAPI() noexcept
    {
        return {
            .IsValid = &VolumeProcess::IsValid,
            .SetPriority = &VolumeProcess::SetPriority,
            .SetAmbient = &VolumeProcess::SetAmbient,
            .SetEffectEnabled = &VolumeProcess::SetEffectEnabled,
            .SetEffectProperty = &VolumeProcess::SetEffectProperty,
            .GetEffectProperty = &VolumeProcess::GetEffectProperty,
        };
    }
}
