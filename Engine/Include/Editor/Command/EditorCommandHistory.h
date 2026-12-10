/*=============================================================================

 File   : EditorCommandHistory.h
 Desc   : 操作のキューと現在の World に対する履歴を所有する

------------------------------------------------------------------------------

 Date   : 2026/12/06
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _EDITOR_COMMAND_HISTORY_H_
#define _EDITOR_COMMAND_HISTORY_H_

#include "Editor/Command/IEditorCommand.h"
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>
#include "API/AssetTypes.h"
#include "API/EntityHandle.h"

namespace Hestia
{
    class SetComponentFieldCmd;
    class SetMaterialPropertyCmd;
    class SetMaterialShaderCmd;

    /// @brief 操作のキューと現在の World に対する履歴を所有する
    class EditorCommandHistory
    {
    public:
        /// @brief コマンドの所有権を受け取り、実行を予約する
        /// @param command 次の反映時点で実行する操作
        /// @param name 失効や適用拒否の通知に添える操作名
        void Enqueue(std::unique_ptr<IEditorCommand> command, std::string name = {});
        /// @brief Scene の永続化対象を変更するコマンドを予約する
        void EnqueueSceneEdit(std::unique_ptr<IEditorCommand> command, std::string name = {});
        /// @brief 型付きの Scene 編集を予約し、同じドラッグ操作の変更を一件にまとめる
        template<class Command>
        void EnqueueSceneEdit(std::unique_ptr<Command> command, std::size_t dragId, std::string name)
        {
            EnqueueDrag(std::move(command), dragId, {}, std::move(name));
        }
        /// @brief フィールド変更を積む。非 0 の dragId は同一ドラッグ内で共通
        void EnqueueFieldEdit(std::unique_ptr<SetComponentFieldCmd> command, std::size_t dragId);
        /// @brief Material の Property 編集を予約し、ドラッグ中は履歴をまとめる
        void EnqueueMaterialEdit(std::unique_ptr<SetMaterialPropertyCmd> command, std::size_t dragId);
        /// @brief Material の Shader 差し替えを予約する
        void EnqueueMaterialEdit(std::unique_ptr<SetMaterialShaderCmd> command);
        /// @brief Undo を予約する
        void RequestUndo();
        /// @brief Redo を予約する
        void RequestRedo();
        /// @brief World の読み取り終了後に保留キューを順に処理する
        /// @param onChange 成功した編集の保存対象を通知する。空 GUID は現在の Scene
        void ApplyPending(const std::function<void(AssetGuid)>& onChange = {});
        /// @brief 現在の World に対する要求と履歴を破棄する
        void Reset();
        /// @brief 生存する Handle を確認し、再展開で差し替わっていた場合は更新する
        bool ResolveEntity(EntityHandle& entity) const;

        bool CanUndo() const noexcept { return !m_undo.empty(); }
        bool CanRedo() const noexcept { return !m_redo.empty(); }
        const std::string& GetStatus() const noexcept { return m_status; }

    private:
        friend class InstantiatePrefabCmd;
        friend class CreateEntityCmd;
        friend struct EntityHierarchyEdit;
        void RememberEntities(std::span<const EntityHandle> entities);
        void RecordRecreatedEntities(std::span<const EntityHandle> previous, std::span<const EntityHandle> current);
        struct Entry
        {
            std::unique_ptr<IEditorCommand> m_command;
            std::size_t m_dragId = 0;
            std::string m_name;
            std::optional<AssetGuid> m_saveTarget;
            EditorCommandResult (*m_continue)(IEditorCommand&, const IEditorCommand&, bool&) = nullptr;
        };

        struct DragOperation
        {
            std::size_t m_id = 0;
            decltype(Entry::m_continue) m_continue = nullptr;
            bool operator==(const DragOperation&) const noexcept = default;
        };

        struct UndoRequest {};
        struct RedoRequest {};
        using Request = std::variant<Entry, UndoRequest, RedoRequest>;

        template<class Command>
        void EnqueueDrag(std::unique_ptr<Command> command, std::size_t dragId, AssetGuid target, std::string name)
        {
            if (!command)
                return;

            // 継続関数が同じ履歴だけを結合し、投入時に確定した具象型で処理する
            m_pending.emplace_back(Entry{ std::move(command), dragId, std::move(name), target,
                [](IEditorCommand& previous, const IEditorCommand& next, bool& hasChange)
                {
                    auto& edit = static_cast<Command&>(previous);
                    const auto result = edit.Continue(static_cast<const Command&>(next));
                    hasChange = edit.HasChange();
                    return result;
                } });
        }
        void Execute(Entry entry, const std::function<void(AssetGuid)>& onChange);
        void MoveHistory(bool undo, const std::function<void(AssetGuid)>& onChange);
        void ShowResult(EditorCommandResult result, const std::string& name);

        std::vector<Request> m_pending;
        std::vector<Entry> m_undo;
        std::vector<Entry> m_redo;
        std::unordered_map<EntityHandle, EntityHandle, EntityHandleHash> m_nextEntities;
        DragOperation m_drag;
        DragOperation m_interruptedDrag;
        std::string m_status;
    };
}

#endif // _EDITOR_COMMAND_HISTORY_H_
