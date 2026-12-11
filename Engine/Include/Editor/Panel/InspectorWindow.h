/*=============================================================================

 File   : InspectorWindow.h
 Desc   : 選択 Entity に対応する Inspector Layout を描画する

------------------------------------------------------------------------------

 Date   : 2026/12/06
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _INSPECTOR_WINDOW_H_
#define _INSPECTOR_WINDOW_H_

#include "Editor/Panel/EditorWindow.h"
#include <array>
#include "API/EntityHandle.h"
#include "Editor/InspectorLayout.h"

namespace Hestia
{
    class Editor;
    class EditorCommandHistory;
    struct GameRuntimeAPI;

    /// @brief 選択 Entity に対応する Inspector Layout を描画する
    class InspectorWindow : public EditorWindow
    {
    public:
        InspectorWindow();
        /// @brief Entity の現在値を表示し、World の変更を保留キューへ積む
        void Draw(Editor& editor, EntityHandle entity, EditorCommandHistory& commands,
            const GameRuntimeAPI* scriptAPI, void* scriptRuntime, bool editing, bool sceneEditing);
        /// @brief 選択変更や Scene 切り替えで検索状態を破棄する
        void Reset();

    private:
        void DrawEntity(Editor& editor, EntityHandle entity, EditorCommandHistory& commands,
            const GameRuntimeAPI* scriptAPI, void* scriptRuntime, bool sceneEditing);
        void DrawScripts(Editor& editor, EntityHandle entity, EditorCommandHistory& commands,
            const GameRuntimeAPI& api, void* runtime, bool sceneEditing);
        void DrawAddActions(EntityHandle entity, EditorCommandHistory& commands, const GameRuntimeAPI& api, void* runtime);
        InspectorLayout m_commonLayout;
        EntityHandle m_entity;
        std::array<char, 128> m_addSearch{};
    };
}

#endif // _INSPECTOR_WINDOW_H_
