/*=============================================================================

 File   : EditorWindows.h
 Desc   : Hierarchy と Inspector の表示と入力状態を管理する。

------------------------------------------------------------------------------

 Date   : 2026/11/30
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _EDITOR_WINDOWS_H_
#define _EDITOR_WINDOWS_H_

#include <array>
#include <optional>
#include <string>
#include <vector>

#include "Editor/EditorCommands.h"

namespace Hestia
{
    /// @brief 現在の Scene にある Entity の親子関係を表示する
    class HierarchyWindow
    {
    public:
        /// @brief ツリーに対する入力を選択 Handle に反映する
        void Draw(EntityHandle& selected, EditorCommandHistory& commands);

    private:
        void DrawNode(EntityHandle entity, EntityHandle& selected, EditorCommandHistory& commands);
        void AcceptParentDrop(EntityHandle parent, EditorCommandHistory& commands);

        std::vector<EntityHandle> m_roots;
    };

    /// @brief 選択 Entity の Component を表示して、編集コマンドを発行する
    class InspectorWindow
    {
    public:
        /// @brief Entity の現在値を表示し、World の変更を保留キューへ積む
        void Draw(EntityHandle entity, EditorCommandHistory& commands);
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

        void DrawEntity(EntityHandle entity, EditorCommandHistory& commands);
        void DrawText(EntityHandle entity, ComponentTypeId componentType, std::size_t fieldIndex,
            std::string current, EditorCommandHistory& commands);
        void DrawNumeric(EntityHandle entity, ComponentTypeId componentType, std::size_t fieldIndex,
            const SerializeFieldDescriptor& field, const SerializedValue& current,
            EditorCommandHistory& commands);

        EntityHandle m_entity;
        std::optional<TextEdit> m_textEdit;
        bool m_textDrawn = false;
        std::optional<NumericEdit> m_numericEdit;
        std::size_t m_nextDragId = 0;
        bool m_numericDrawn = false;
    };
}

#endif // _EDITOR_WINDOWS_H_
