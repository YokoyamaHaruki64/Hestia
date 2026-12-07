/*=============================================================================

 File   : EditorWindow.cpp
 Desc   : Editor パネル共通の表示とフォーカスを扱う

------------------------------------------------------------------------------

 Date   : 2026/12/06
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Editor/Panel/EditorWindow.h"

#include "imgui_internal.h"

namespace Hestia
{
    bool EditorWindow::Begin(ImGuiWindowFlags flags, bool* open)
    {
        const bool visible = ImGui::Begin(m_title, open, flags);
        m_window = ImGui::GetCurrentWindowRead();
        return visible;
    }

    bool EditorWindow::HasFocus() const
    {
        // 子ウィンドウとコンテキストメニューの入力も、元のパネルに帰属する
        auto* focused = ImGui::GetCurrentContext()->NavWindow;
        return m_window && m_window->Active && focused && ImGui::IsWindowChildOf(focused, m_window, true, false);
    }

    void EditorWindow::SetState(EditorWindowState state)
    {
        if (m_state == state)
            return;
        m_state = state;
        OnStateChanged(state);
    }
}
