/*=============================================================================

 File   : EditorWindow.h
 Desc   : Editor パネルが共有するフォーカスと表示状態。

------------------------------------------------------------------------------

 Date   : 2026/12/04
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _EDITOR_WINDOW_H_
#define _EDITOR_WINDOW_H_

#include "imgui.h"

struct ImGuiWindow;

namespace Hestia
{
    enum class EditorWindowKind { Game, Scene, Hierarchy, Inspector, AssetBrowser, Performance, MaterialEditor, Settings };
    enum class EditorWindowState { None, SemiSelect, Select };

    /// @brief 各パネルの状態と、ImGui のフォーカスとの対応を持つ。
    class EditorWindow
    {
    public:
        virtual ~EditorWindow() = default;

    protected:
        EditorWindow(EditorWindowKind kind, const char* title) noexcept : m_kind(kind), m_title(title) {}
        /// @brief パネルを開き、Editor がフォーカスを照合する対象を記録する。
        bool Begin(ImGuiWindowFlags flags = 0, bool* open = nullptr);
        EditorWindowState GetState() const noexcept { return m_state; }
        virtual void OnStateChanged(EditorWindowState) {}

    private:
        friend class Editor;

        bool HasFocus() const;
        void SetState(EditorWindowState state);

        EditorWindowKind m_kind;
        const char* m_title;
        ImGuiWindow* m_window = nullptr;
        EditorWindowState m_state = EditorWindowState::None;
    };
}

#endif // _EDITOR_WINDOW_H_
