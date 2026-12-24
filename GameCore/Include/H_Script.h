/*=============================================================================

 File   : H_Script.h
 Desc   : Script が使う Facade と共有型をまとめる。

------------------------------------------------------------------------------

 Date   : 2026/11/27
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _GAME_CORE_H_SCRIPT_H_
#define _GAME_CORE_H_SCRIPT_H_

#include "Engine/Include/API/AssetTypes.h"
#include "Engine/Include/API/EntityHandle.h"
#include "Engine/Include/API/ScriptFieldValue.h"
#include "GameCore/Include/ECSFacade/MeshRenderer.h"
#include "GameCore/Include/ECSFacade/Transform.h"
#include "GameCore/Include/ECSFacade/Volume.h"
#include "Utility/Include/H_Math.h"

#include "GameCore/Include/Facade/GameAssets.h"
#include "GameCore/Include/Facade/GameInput.h"
#include "GameCore/Include/Facade/GameLogger.h"
#include "GameCore/Include/Facade/GameScene.h"
#include "GameCore/Include/Facade/GameTime.h"
#include "Runtime/ScriptRef.h"
#include "Runtime/World.h"

namespace HestiaGame
{
    // DLL の境界で使う型のうち、Script の操作に必要な名前を公開する
    using Hestia::EntityHandle;
    using Hestia::ParentMode;
    using Hestia::Space;
    using Hestia::InspectorMode;

    using Hestia::AssetGuid;
    // 数学型は通常型を Script と共有する
    using ::Matrix3x3;
    using ::Matrix4x4;
    using ::Quaternion;
    using ::Vector2;
    using ::Vector3;
    using ::Vector4;
    namespace Math = ::Math;
}

// Script の名前空間に関係なく、一括 include で Game 向けの名前を使えるようにする
using namespace HestiaGame;

#endif // _GAME_CORE_H_SCRIPT_H_
