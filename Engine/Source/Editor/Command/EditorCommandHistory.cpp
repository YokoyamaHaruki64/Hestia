/*=============================================================================

 File   : EditorCommandHistory.cpp
 Desc   : 操作のキューと現在の World に対する履歴を所有する

------------------------------------------------------------------------------

 Date   : 2026/12/06
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Editor/Command/EditorCommandHistory.h"

#include "Editor/Command/EntityEditCommands.h"
#include "Editor/Command/MaterialCommands.h"
#include <utility>
#include "ECS/ECSSystem.h"

namespace Hestia
{
    void EditorCommandHistory::Enqueue(std::unique_ptr<IEditorCommand> command, std::string name)
    {
        if (command)
            m_pending.emplace_back(Entry{ std::move(command), 0, std::move(name) });
    }

    void EditorCommandHistory::EnqueueSceneEdit(std::unique_ptr<IEditorCommand> command, std::string name)
    {
        if (command)
            m_pending.emplace_back(Entry{ std::move(command), 0, std::move(name), AssetGuid{} });
    }

    template<class Command>
    void EditorCommandHistory::EnqueueDrag(std::unique_ptr<Command> command, std::size_t dragId,
        AssetGuid target, std::string name)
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

    void EditorCommandHistory::EnqueueFieldEdit(std::unique_ptr<SetComponentFieldCmd> command, std::size_t dragId)
    {
        EnqueueDrag(std::move(command), dragId, {}, {});
    }

    void EditorCommandHistory::EnqueueMaterialEdit(std::unique_ptr<SetMaterialPropertyCmd> command, std::size_t dragId)
    {
        if (!command)
            return;
        const auto guid = command->m_material;
        EnqueueDrag(std::move(command), dragId, guid, "Edit Material Property");
    }

    void EditorCommandHistory::EnqueueMaterialEdit(std::unique_ptr<SetMaterialShaderCmd> command)
    {
        if (command)
        {
            const auto guid = command->m_material;
            m_pending.emplace_back(Entry{ std::move(command), 0, "Change Material Shader", guid });
        }
    }

    void EditorCommandHistory::RequestUndo()
    {
        m_pending.emplace_back(UndoRequest{});
    }

    void EditorCommandHistory::RequestRedo()
    {
        m_pending.emplace_back(RedoRequest{});
    }

    void EditorCommandHistory::ApplyPending(const std::function<void(AssetGuid)>& onChange)
    {
        if (m_pending.empty())
            return;

        // 適用中に積まれた要求は次のフレームで処理する
        auto pending = std::exchange(m_pending, {});
        for (auto& request : pending)
        {
            if (auto* entry = std::get_if<Entry>(&request))
                Execute(std::move(*entry), onChange);
            else
                MoveHistory(std::holds_alternative<UndoRequest>(request), onChange);
        }
    }

    void EditorCommandHistory::Reset()
    {
        m_pending.clear();
        m_undo.clear();
        m_redo.clear();
        m_nextEntities.clear();
        m_dragId = 0;
        m_interruptedDragId = 0;
        m_status.clear();
    }

    bool EditorCommandHistory::ResolveEntity(EntityHandle& entity) const
    {
        // 何度か再展開された場合は、元の Handle から生存する世代までたどる
        for (auto current = entity; current.IsValid();)
        {
            if (ECSSystem::GetLiveEntitySlot(current))
            {
                entity = current;
                return true;
            }
            const auto found = m_nextEntities.find(current);
            if (found == m_nextEntities.end())
                return false;
            current = found->second;
        }
        return false;
    }

    void EditorCommandHistory::RememberEntities(std::span<const EntityHandle> entities)
    {
        for (const auto entity : entities)
            m_nextEntities.insert_or_assign(entity, EntityHandle{});
    }

    void EditorCommandHistory::RecordRecreatedEntities(std::span<const EntityHandle> previous,
        std::span<const EntityHandle> current)
    {
        for (std::size_t index = 0; index < previous.size(); ++index)
            m_nextEntities.insert_or_assign(previous[index], current[index]);
    }

    void EditorCommandHistory::Execute(Entry entry, const std::function<void(AssetGuid)>& onChange)
    {
        // ドラッグ中の競合後は残りの入力で同じフィールドを上書きしない
        if (entry.m_dragId != 0 && entry.m_dragId == m_interruptedDragId)
            return;
        if (entry.m_dragId != 0 && entry.m_dragId == m_dragId && !m_undo.empty() &&
            m_undo.back().m_dragId == m_dragId && m_undo.back().m_continue == entry.m_continue)
        {
            auto& previousEntry = m_undo.back();
            bool hasChange = false;
            const auto result = entry.m_continue(*previousEntry.m_command, *entry.m_command, hasChange);
            if (result == EditorCommandResult::Expired)
                m_interruptedDragId = m_dragId;
            ShowResult(result, previousEntry.m_name);
            if (result == EditorCommandResult::Applied)
            {
                if (onChange && entry.m_saveTarget)
                    onChange(*entry.m_saveTarget);
                if (!hasChange)
                    m_undo.pop_back();
            }
            return;
        }

        // 初回の適用に成功した操作だけを履歴に積む
        m_dragId = entry.m_dragId;
        const auto result = entry.m_command->Execute();
        ShowResult(result, entry.m_name);
        if (result == EditorCommandResult::Applied && onChange && entry.m_saveTarget)
            onChange(*entry.m_saveTarget);
        if (result == EditorCommandResult::Applied && entry.m_command->CanUndo())
        {
            m_redo.clear();
            m_undo.push_back(std::move(entry));
        }
        else if (result == EditorCommandResult::Expired)
            m_interruptedDragId = m_dragId;
    }

    void EditorCommandHistory::MoveHistory(bool undo, const std::function<void(AssetGuid)>& onChange)
    {
        // 履歴操作によって適用先が変わるため、進行中のドラッグを終了する
        if (m_dragId != 0)
            m_interruptedDragId = m_dragId;
        m_dragId = 0;

        auto& from = undo ? m_undo : m_redo;
        auto& to = undo ? m_redo : m_undo;
        if (from.empty())
            return;

        // 失効した要素を飛び越えて別の編集を戻さない
        auto& entry = from.back();
        const bool resolved = undo ? entry.m_command->ResolveUndoEntities(*this) : entry.m_command->ResolveEntities(*this);
        const auto result = resolved ? (undo ? entry.m_command->Undo() : entry.m_command->Redo()) : EditorCommandResult::Expired;
        ShowResult(result, entry.m_name);
        if (result == EditorCommandResult::Applied)
        {
            if (onChange && entry.m_saveTarget)
                onChange(*entry.m_saveTarget);
            to.push_back(std::move(entry));
            from.pop_back();
        }
        else if (result == EditorCommandResult::Expired)
            from.pop_back();
    }

    void EditorCommandHistory::ShowResult(EditorCommandResult result, const std::string& name)
    {
        m_status.clear();
        if (result == EditorCommandResult::Expired)
            m_status = "Edit expired: the target or its value changed.";
        else if (result == EditorCommandResult::Rejected)
            m_status = "Edit rejected: the operation could not be applied.";

        if (!m_status.empty() && !name.empty())
            m_status = name + " - " + m_status;
    }
}
