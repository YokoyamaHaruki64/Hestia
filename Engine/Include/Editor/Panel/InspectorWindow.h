/*=============================================================================

 File   : InspectorWindow.h
 Desc   : 選択 Entity の Component を表示して、編集コマンドを発行する

------------------------------------------------------------------------------

 Date   : 2026/12/06
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _INSPECTOR_WINDOW_H_
#define _INSPECTOR_WINDOW_H_

#include "Editor/Panel/EditorWindow.h"
#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include "API/EntityHandle.h"
#include "ECS/ComponentRegistry.h"

namespace Hestia
{
    class Editor;
    class EditorCommandHistory;
    struct GameRuntimeAPI;

    /// @brief 選択 Entity の Component を表示して、編集コマンドを発行する
    class InspectorWindow : public EditorWindow
    {
    public:
        InspectorWindow() : EditorWindow(EditorWindowKind::Inspector, "Inspector") {}
        /// @brief Entity の現在値を表示し、World の変更を保留キューへ積む
        void Draw(Editor& editor, EntityHandle entity, EditorCommandHistory& commands,
            const GameRuntimeAPI* scriptAPI, void* scriptRuntime, bool editing, bool sceneEditing);
        /// @brief 選択変更や Scene 切り替えで編集中の値を破棄する
        void Reset();

    private:
        struct TextEdit
        {
            ComponentTypeId m_componentType;
            std::size_t m_fieldIndex;
            std::string m_buffer;
        };

        struct NumericEdit
        {
            ComponentTypeId m_componentType;
            std::size_t m_fieldIndex;
            std::size_t m_dragId;
            std::array<float, 3> m_axes;
        };

        void DrawEntity(Editor& editor, EntityHandle entity, EditorCommandHistory& commands,
            const GameRuntimeAPI* scriptAPI, void* scriptRuntime, bool sceneEditing);
        void DrawScripts(Editor& editor, EntityHandle entity, EditorCommandHistory& commands,
            const GameRuntimeAPI& api, void* runtime);
        void DrawAddActions(EntityHandle entity, EditorCommandHistory& commands, const GameRuntimeAPI& api, void* runtime);
        void DrawText(EntityHandle entity, ComponentTypeId componentType, std::size_t fieldIndex,
            std::string current, EditorCommandHistory& commands);
        void DrawNumeric(EntityHandle entity, ComponentTypeId componentType, std::size_t fieldIndex,
            const SerializeFieldDescriptor& field, const SerializedValue& current,
            EditorCommandHistory& commands);

        EntityHandle m_entity;
        std::array<char, 128> m_addSearch{};
        std::optional<TextEdit> m_textEdit;
        bool m_textDrawn = false;
        std::optional<NumericEdit> m_numericEdit;
        std::size_t m_nextDragId = 0;
        bool m_numericDrawn = false;
    };
}

#endif // _INSPECTOR_WINDOW_H_
