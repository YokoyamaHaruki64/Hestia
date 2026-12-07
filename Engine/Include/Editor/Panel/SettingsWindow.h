/*=============================================================================

 File   : SettingsWindow.h
 Desc   : Scene 固有の設定を表示して編集する

------------------------------------------------------------------------------

 Date   : 2026/12/07
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _SETTINGS_WINDOW_H_
#define _SETTINGS_WINDOW_H_

#include "Editor/Panel/EditorWindow.h"

namespace Hestia
{
    class Editor;
    class EditorCommandHistory;

    /// @brief Scene の設定を表示して編集する
    class SettingsWindow : public EditorWindow
    {
    public:
        SettingsWindow() : EditorWindow(EditorWindowKind::Settings, "Settings") {}

        /// @brief ツールバーからパネルの表示を切り替える
        void Toggle() noexcept { m_open = !m_open; }

        /// @brief Scene の Texture 設定を表示し、変更を保留キューへ積む
        void Draw(Editor& editor, EditorCommandHistory& commands, bool editing);

    private:
        bool m_open = false;
    };
}

#endif // _SETTINGS_WINDOW_H_
