/*=============================================================================

 File   : LambdaEditorCommand.cpp
 Desc   : ラムダが保持する状態を使って可逆操作を実行する

------------------------------------------------------------------------------

 Date   : 2026/12/06
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Editor/Command/LambdaEditorCommand.h"

#include <utility>

namespace Hestia
{
    LambdaEditorCommand::LambdaEditorCommand(Action execute, Action undo, Action redo)
        : m_execute(std::move(execute)), m_undo(std::move(undo)), m_redo(std::move(redo))
    {
    }

    EditorCommandResult LambdaEditorCommand::Execute()
    {
        // 初回適用前に Undo と Redo の操作が揃っていることを確認する
        if (!m_execute || !m_undo || !m_redo)
            return EditorCommandResult::Rejected;
        return m_execute();
    }

    EditorCommandResult LambdaEditorCommand::Undo()
    {
        return m_undo ? m_undo() : EditorCommandResult::Rejected;
    }

    EditorCommandResult LambdaEditorCommand::Redo()
    {
        return m_redo ? m_redo() : EditorCommandResult::Rejected;
    }
}
