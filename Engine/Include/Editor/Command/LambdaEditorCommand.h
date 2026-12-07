/*=============================================================================

 File   : LambdaEditorCommand.h
 Desc   : ラムダが保持する状態を使って可逆操作を実行する

------------------------------------------------------------------------------

 Date   : 2026/12/06
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _LAMBDA_EDITOR_COMMAND_H_
#define _LAMBDA_EDITOR_COMMAND_H_

#include "Editor/Command/IEditorCommand.h"
#include <functional>

namespace Hestia
{
    /// @brief ラムダが保持する状態を使って可逆操作を実行する
    class LambdaEditorCommand final : public IEditorCommand
    {
    public:
        using Action = std::function<EditorCommandResult()>;

        /// @brief 各操作を担当する 3 つのラムダを所有する
        /// @param execute 変更を初めて適用する処理
        /// @param undo 記録しておいた変更前の状態に戻す処理
        /// @param redo 記録しておいた変更後の状態を適用する処理
        LambdaEditorCommand(Action execute, Action undo, Action redo);
        EditorCommandResult Execute() override;
        EditorCommandResult Undo() override;
        EditorCommandResult Redo() override;

    private:
        Action m_execute;
        Action m_undo;
        Action m_redo;
    };
}

#endif // _LAMBDA_EDITOR_COMMAND_H_
