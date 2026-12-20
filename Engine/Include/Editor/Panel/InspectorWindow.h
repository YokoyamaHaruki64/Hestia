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
#include "Editor/InspectorUI.h"
#include <array>
#include "API/EntityHandle.h"
#include "Editor/InspectorLayout.h"
#include "Editor/InspectorUI.h"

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
        InspectorUI::InputTextState m_scriptText;       // Script の文字列の欄の確定前の値
        InspectorUI::DragRotationState m_scriptRotation; // Script の回転の欄の操作中の Euler 角
        std::string m_scriptDragField;                  // ドラッグ中の Script の欄（Script の GUID と欄の名前）
        std::size_t m_scriptDragId = 0;                 // ドラッグ中の欄の変更をまとめる履歴の番号
    };
}

#endif // _INSPECTOR_WINDOW_H_
