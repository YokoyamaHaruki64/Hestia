/*=============================================================================

 File   : ImGuiUtil.cpp
 Desc   : Editor が共用する ImGui の補助処理

------------------------------------------------------------------------------

 Date   : 2026/12/06
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Editor/ImGuiUtil.h"

namespace Hestia
{
    namespace
    {
        int ResizeText(ImGuiInputTextCallbackData* data)
        {
            auto& text = *static_cast<std::string*>(data->UserData);
            text.resize(data->BufTextLen);
            data->Buf = text.data();
            return 0;
        }
    }

    bool ImGuiUtil::InputText(const char* label, std::string& text, ImGuiInputTextFlags flags)
    {
        return ImGui::InputText(label, text.data(), text.capacity() + 1,
            flags | ImGuiInputTextFlags_CallbackResize, ResizeText, &text);
    }
}
