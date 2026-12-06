/*=============================================================================

 File   : ImGuiUtil.h
 Desc   : Editor が共用する ImGui の補助処理

------------------------------------------------------------------------------

 Date   : 2026/12/06
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _IM_GUI_UTIL_H_
#define _IM_GUI_UTIL_H_

#include <string>
#include "imgui.h"

namespace Hestia
{
    namespace ImGuiUtil
    {
        /// @brief std::string を編集し、指定されたフラグに従って入力結果を返す
        bool InputText(const char* label, std::string& text, ImGuiInputTextFlags flags = 0);
    }
}

#endif // _IM_GUI_UTIL_H_
