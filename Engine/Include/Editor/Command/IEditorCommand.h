/*=============================================================================

 File   : IEditorCommand.h
 Desc   : Editor コマンドの契約と実行結果

------------------------------------------------------------------------------

 Date   : 2026/12/06
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _I_EDITOR_COMMAND_H_
#define _I_EDITOR_COMMAND_H_

namespace Hestia
{
    class EditorCommandHistory;

    /// @brief World への適用と履歴の処理結果
    enum class EditorCommandResult
    {
        Applied,
        NoChange,
        Rejected,
        Expired
    };

    /// @brief Editor が実行キューと履歴で所有する可逆操作
    class IEditorCommand
    {
    public:
        virtual ~IEditorCommand() = default;

        /// @brief 対象と入力を確認し、変更を初回適用する
        virtual EditorCommandResult Execute() = 0;
        /// @brief 対象と現在値を確認し、記録した変更前の状態へ戻す
        virtual EditorCommandResult Undo() = 0;
        /// @brief 対象と現在値を確認し、記録した変更後の状態を適用する
        virtual EditorCommandResult Redo() = 0;
        /// @brief 適用後に Undo 履歴へ記録する操作なら true。
        virtual bool CanUndo() const noexcept { return true; }

    private:
        friend class EditorCommandHistory;
        // 同じ対象を変更する Undo／Redo では共通の参照解決を使う
        virtual bool ResolveEntities(const EditorCommandHistory&) { return true; }
        virtual bool ResolveUndoEntities(const EditorCommandHistory& history) { return ResolveEntities(history); }
    };
}

#endif // _I_EDITOR_COMMAND_H_
