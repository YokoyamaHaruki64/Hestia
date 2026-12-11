/*=============================================================================

 File   : HierarchyWindow.h
 Desc   : 現在の Scene にある Entity の親子関係を表示する

------------------------------------------------------------------------------

 Date   : 2026/12/06
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _HIERARCHY_WINDOW_H_
#define _HIERARCHY_WINDOW_H_

#include "Editor/Panel/EditorWindow.h"
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>
#include "API/EntityHandle.h"

namespace Hestia
{
    class Editor;
    class EditorCommandHistory;

    /// @brief 現在の Scene にある Entity の親子関係を表示する
    class HierarchyWindow : public EditorWindow
    {
    public:
        HierarchyWindow() : EditorWindow(EditorWindowKind::Hierarchy, "Hierarchy") {}
        /// @brief ツリーに対する入力を選択 Handle に反映する
        void Draw(Editor& editor, EditorCommandHistory& commands, bool editing, bool sceneEditing);
        EntityHandle GetSelection() const noexcept { return m_selected; }
        /// @brief Entity の選択と改名入力を終了する
        void ResetSelection() noexcept;
        /// @brief 生成済みのルートを選択し、表示できるよう祖先を展開する
        void SelectCreated(EntityHandle entity);
        /// @brief World の再構築時に選択と開閉状態を破棄する
        void Reset();

    private:
        struct Row
        {
            EntityHandle m_entity;
            int m_depth;
        };

        struct RenameEdit
        {
            EntityHandle m_entity;
            std::string m_name;
            bool m_focus = true;
        };

        void OnStateChanged(EditorWindowState state) override;
        void CollectRows();
        void AppendRows(EntityHandle entity, int depth);
        void DrawRow(Editor& editor, const Row& row, EditorCommandHistory& commands, bool sceneEditing);
        void DrawRootMenu(Editor& editor, const char* popupId);
        void DrawRename(EditorCommandHistory& commands);
        void AcceptDrop(EntityHandle parent, EditorCommandHistory& commands, bool sceneEditing);

        EntityHandle m_selected;
        std::optional<RenameEdit> m_rename;
        bool m_renameDrawn = false;
        std::unordered_set<EntityHandle, EntityHandleHash> m_expanded;
        std::vector<EntityHandle> m_roots;
        std::vector<Row> m_rows;
    };
}

#endif // _HIERARCHY_WINDOW_H_
