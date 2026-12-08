/*=============================================================================

 File   : SceneSettings.h
 Desc   : Scene単位で保存する設定を定義する。

------------------------------------------------------------------------------

 Date   : 2026/12/07
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _SCENE_SETTINGS_H_
#define _SCENE_SETTINGS_H_

#include "Engine/Include/API/AssetTypes.h"

namespace Hestia
{
    /// @brief Sceneで使用する設定値。
    struct SceneSettings
    {
        AssetGuid m_skyTexture;
        AssetGuid m_skyMaterial;
    };
}

#endif // _SCENE_SETTINGS_H_
