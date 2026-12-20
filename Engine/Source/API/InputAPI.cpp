/*=============================================================================

 File   : InputAPI.cpp
 Desc   : InputSystem の入力照会とカーソル設定を Game へ渡すテーブルを作る。

------------------------------------------------------------------------------

 Date   : 2026/12/20
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "API/InputAPI.h"
#include "Input/InputSystem.h"

namespace Hestia
{
    InputAPI CreateInputAPI() noexcept
    {
        return {
            &InputSystem::KeyHold, &InputSystem::KeyDown, &InputSystem::KeyRelease,
            &InputSystem::MouseHold, &InputSystem::MouseDown, &InputSystem::MouseRelease,
            &InputSystem::MousePosition, &InputSystem::DeltaPosition, &InputSystem::DeltaScroll,
            &InputSystem::SetCursorLockMode, &InputSystem::GetCursorLockMode,
            &InputSystem::SetCursorVisible, &InputSystem::GetCursorVisible,
        };
    }
}
