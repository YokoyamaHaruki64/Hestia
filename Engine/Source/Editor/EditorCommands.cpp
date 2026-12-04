/*=============================================================================

 File   : EditorCommands.cpp
 Desc   : 保留した World の操作を適用し、Undo／Redo の履歴を進める。

------------------------------------------------------------------------------

 Date   : 2026/11/30
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Editor/EditorCommands.h"

#include <cmath>
#include <utility>

#include "API/ECSProcess/TransformAPI.h"
#include "Engine/Include/API/GameRuntimeAPI.h"
#include "Engine/Include/API/ScriptFieldValue.h"
#include "ECS/ECSSystem.h"
#include "Transform/TransformData.h"

namespace Hestia
{
    namespace
    {
        bool EqualFieldValue(const SerializeFieldDescriptor& field,
            const SerializedValue& lhs, const SerializedValue& rhs)
        {
            if (lhs == rhs)
                return true;
            if (field.valueType != typeid(Quaternion))
                return false;

            // 保存表現には回転の符号違いと、Setter の正規化による丸めが現れる
            const auto a = SerializeDetail::FromSerializedValue<Quaternion>(lhs);
            const auto b = SerializeDetail::FromSerializedValue<Quaternion>(rhs);
            if (!a || !b)
                return false;

            const float dot = a->x * b->x + a->y * b->y + a->z * b->z + a->w * b->w;
            const float sign = dot < 0.0f ? -1.0f : 1.0f;
            constexpr float tolerance = 1.0e-6f;
            return std::abs(a->x - sign * b->x) <= tolerance &&
                std::abs(a->y - sign * b->y) <= tolerance &&
                std::abs(a->z - sign * b->z) <= tolerance &&
                std::abs(a->w - sign * b->w) <= tolerance;
        }
    }

    SetScriptFieldCmd::SetScriptFieldCmd(const GameRuntimeAPI& api, void* runtime, EntityHandle entity,
        AssetGuid script, std::string name, SerializedValue value)
        : m_api(api), m_runtime(runtime), m_entity(entity), m_script(script), m_name(std::move(name)),
          m_after(std::move(value))
    {
    }

    EditorCommandResult SetScriptFieldCmd::Execute()
    {
        return Apply(m_after, nullptr);
    }

    EditorCommandResult SetScriptFieldCmd::Undo()
    {
        return m_before ? Apply(*m_before, &m_after) : EditorCommandResult::Rejected;
    }

    EditorCommandResult SetScriptFieldCmd::Redo()
    {
        return m_before ? Apply(m_after, &*m_before) : EditorCommandResult::Rejected;
    }

    EditorCommandResult SetScriptFieldCmd::Apply(const SerializedValue& value, const SerializedValue* expected)
    {
        if (!ECSSystem::GetLiveEntitySlot(m_entity))
            return EditorCommandResult::Expired;

        // 同じフィールドをゲーム側が変更していたら、その変更を履歴で上書きしない
        struct FieldState { SerializedValue m_value; InspectorMode m_mode; };
        auto collect = [](void* context, const ScriptFieldValue& field)
        {
            *static_cast<FieldState*>(context) = { field.m_value, field.m_options.m_mode };
        };
        FieldState current{};
        if (!m_api.ReadScriptField(m_runtime, m_entity, m_script, m_name, &current, collect) ||
            (expected && current.m_value != *expected))
            return EditorCommandResult::Expired;
        if (current.m_mode != InspectorMode::Editable)
            return EditorCommandResult::Rejected;
        if (current.m_value == value)
            return EditorCommandResult::NoChange;
        if (!m_api.WriteScriptField(m_runtime, m_entity, m_script, m_name, value))
            return EditorCommandResult::Rejected;

        // 型変換後の値を履歴へ残し、float などの丸めを次の比較で許容する
        if (!expected)
        {
            FieldState actual{};
            if (!m_api.ReadScriptField(m_runtime, m_entity, m_script, m_name, &actual, collect))
                return EditorCommandResult::Expired;
            if (actual.m_value == current.m_value)
                return EditorCommandResult::NoChange;
            m_before = std::move(current.m_value);
            m_after = std::move(actual.m_value);
        }
        return EditorCommandResult::Applied;
    }

    SetComponentFieldCmd::SetComponentFieldCmd(EntityHandle entity, ComponentTypeId componentType,
        std::size_t fieldIndex, SerializedValue value)
        : m_entity(entity), m_componentType(componentType), m_fieldIndex(fieldIndex), m_after(std::move(value))
    {
    }

    EditorCommandResult SetComponentFieldCmd::Execute()
    {
        return ApplyValue(m_after, nullptr, FieldChange::FirstEdit);
    }

    EditorCommandResult SetComponentFieldCmd::Undo()
    {
        if (!m_before)
            return EditorCommandResult::Rejected;
        return ApplyValue(*m_before, &m_after, FieldChange::Undo);
    }

    EditorCommandResult SetComponentFieldCmd::Redo()
    {
        if (!m_before)
            return EditorCommandResult::Rejected;
        return ApplyValue(m_after, &*m_before, FieldChange::Redo);
    }

    EditorCommandResult SetComponentFieldCmd::Continue(const SetComponentFieldCmd& next)
    {
        // 一つの履歴で更新できるのは同じ Entity の同じフィールド
        if (!m_before || m_entity != next.m_entity || m_componentType != next.m_componentType ||
            m_fieldIndex != next.m_fieldIndex)
            return EditorCommandResult::Rejected;
        return ApplyValue(next.m_after, &m_after, FieldChange::ContinueEdit);
    }

    bool SetComponentFieldCmd::HasChange() const
    {
        return m_before && *m_before != m_after;
    }

    EditorCommandResult SetComponentFieldCmd::ApplyValue(const SerializedValue& value,
        const SerializedValue* expected, FieldChange change)
    {
        // Archetype 移行に備え、Handle から現在の列と行を解決する
        const auto* slot = ECSSystem::GetLiveEntitySlot(m_entity);
        if (slot == nullptr)
            return EditorCommandResult::Expired;
        const auto column = slot->m_archetype->FindColumn(m_componentType);
        const auto& components = slot->m_archetype->GetLayout().m_components;
        if (column >= components.size())
            return EditorCommandResult::Expired;

        const auto& component = *components[column].m_info;
        if (m_fieldIndex >= component.serializeFields.size())
            return EditorCommandResult::Rejected;
        const auto& field = component.serializeFields[m_fieldIndex];
        if (field.inspectorMode != InspectorFieldMode::Editable)
            return EditorCommandResult::Rejected;

        // 同じ値をゲーム側が変更した後は、過去の編集値で上書きしない
        auto* data = slot->m_chunk->GetElement(column, slot->m_row);
        auto current = field.read(data, m_entity);
        if (expected != nullptr && !EqualFieldValue(field, current, *expected))
            return EditorCommandResult::Expired;

        // 入力値は Inspector の座標系、履歴の値は保存フィールドの座標系で扱う
        const bool fromInspector = change == FieldChange::FirstEdit || change == FieldChange::ContinueEdit;
        if (fromInspector && field.inspectorRead)
        {
            if (EqualFieldValue(field, field.ReadForInspector(data, m_entity), value))
                return EditorCommandResult::NoChange;
        }
        else if (EqualFieldValue(field, current, value))
            return EditorCommandResult::NoChange;

        const bool applied = fromInspector ? field.WriteForInspector(data, m_entity, value) :
            field.write(data, m_entity, value);
        if (!applied)
            return EditorCommandResult::Rejected;

        // Setter が構成を変えた場合も、適用結果は現在の行から読み取る
        slot = ECSSystem::GetLiveEntitySlot(m_entity);
        if (slot == nullptr)
            return EditorCommandResult::Expired;
        const auto currentColumn = slot->m_archetype->FindColumn(m_componentType);
        if (currentColumn >= slot->m_archetype->GetLayout().m_components.size())
            return EditorCommandResult::Expired;
        auto actual = field.read(slot->m_chunk->GetElement(currentColumn, slot->m_row), m_entity);
        if (EqualFieldValue(field, current, actual))
            return EditorCommandResult::NoChange;

        // Undo 後の値も Setter が決めるため、次の Redo に実値を使う
        if (change == FieldChange::FirstEdit)
            m_before = std::move(current);
        if (change == FieldChange::Undo)
            m_before = std::move(actual);
        else
            m_after = std::move(actual);
        return EditorCommandResult::Applied;
    }

    SetEntityActiveCmd::SetEntityActiveCmd(EntityHandle entity, bool active) : m_entity(entity), m_after(active)
    {
    }

    EditorCommandResult SetEntityActiveCmd::Execute()
    {
        // 初回に限り、変更直前の Active を履歴に記録する
        const auto current = ReadActive();
        if (!current)
            return EditorCommandResult::Expired;

        const auto result = WriteActive(*current, m_after);
        if (result == EditorCommandResult::Applied)
            m_before = *current;
        return result;
    }

    EditorCommandResult SetEntityActiveCmd::Undo()
    {
        // 変更後の値をゲーム側が書き換えていたら、上書きせず失効させる
        if (!m_before)
            return EditorCommandResult::Rejected;
        if (ReadActive() != m_after)
            return EditorCommandResult::Expired;
        return WriteActive(m_after, *m_before);
    }

    EditorCommandResult SetEntityActiveCmd::Redo()
    {
        // Undo で戻した値が残っている場合に再適用する
        if (!m_before)
            return EditorCommandResult::Rejected;
        if (ReadActive() != *m_before)
            return EditorCommandResult::Expired;
        return WriteActive(*m_before, m_after);
    }

    std::optional<bool> SetEntityActiveCmd::ReadActive() const
    {
        const Entity* entity = ECSSystem::GetEntity(m_entity);
        if (entity == nullptr || entity->IsDestroy())
            return std::nullopt;
        return entity->IsActive();
    }

    EditorCommandResult SetEntityActiveCmd::WriteActive(bool current, bool value)
    {
        if (current == value)
            return EditorCommandResult::NoChange;
        if (!ECSSystem::SetActive(m_entity, value))
            return EditorCommandResult::Rejected;

        // 通知先が Entity を破棄したり Active を戻したりできるため、適用後の値を確認する
        const auto actual = ReadActive();
        if (!actual)
            return EditorCommandResult::Expired;
        return *actual == value ? EditorCommandResult::Applied : EditorCommandResult::NoChange;
    }

    ReparentEntityCmd::ReparentEntityCmd(EntityHandle entity, EntityHandle parent)
        : m_entity(entity), m_parent(parent)
    {
    }

    EditorCommandResult ReparentEntityCmd::Execute()
    {
        // 現在の親を記録し、付け替える時点での World TRS を維持する
        const auto previousParent = ReadParent();
        if (!previousParent)
            return EditorCommandResult::Expired;
        if (*previousParent == m_parent)
            return EditorCommandResult::NoChange;
        if (!TransformAPIImpl::SetParent(m_entity, m_parent, ParentMode::KeepWorld))
            return EditorCommandResult::Rejected;

        m_previousParent = previousParent;
        return EditorCommandResult::Applied;
    }

    EditorCommandResult ReparentEntityCmd::Undo()
    {
        if (!m_previousParent)
            return EditorCommandResult::Rejected;
        return RestoreParent(m_parent, *m_previousParent);
    }

    EditorCommandResult ReparentEntityCmd::Redo()
    {
        if (!m_previousParent)
            return EditorCommandResult::Rejected;
        return RestoreParent(*m_previousParent, m_parent);
    }

    std::optional<EntityHandle> ReparentEntityCmd::ReadParent() const
    {
        if (ECSSystem::GetLiveEntitySlot(m_entity) == nullptr)
            return std::nullopt;

        return ECSSystem::GetComponent<const TransformHierarchy>(m_entity)->m_parent;
    }

    EditorCommandResult ReparentEntityCmd::RestoreParent(EntityHandle expected, EntityHandle parent)
    {
        // ゲーム側で親が変わった場合や、復元先の親が消えた場合は履歴を失効させる
        if (ReadParent() != expected)
            return EditorCommandResult::Expired;
        if (parent.IsValid() && ECSSystem::GetLiveEntitySlot(parent) == nullptr)
            return EditorCommandResult::Expired;

        // 付け替え以降の移動や回転を含め、その瞬間の World TRS を維持する
        return TransformAPIImpl::SetParent(m_entity, parent, ParentMode::KeepWorld) ?
            EditorCommandResult::Applied : EditorCommandResult::Rejected;
    }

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

    void EditorCommandHistory::Enqueue(std::unique_ptr<IEditorCommand> command, std::string name)
    {
        if (command)
            m_pending.emplace_back(Entry{ std::move(command), 0, std::move(name) });
    }

    void EditorCommandHistory::EnqueueFieldEdit(std::unique_ptr<SetComponentFieldCmd> command, std::size_t dragId)
    {
        if (command)
            m_pending.emplace_back(Entry{ std::move(command), dragId });
    }

    void EditorCommandHistory::RequestUndo()
    {
        m_pending.emplace_back(UndoRequest{});
    }

    void EditorCommandHistory::RequestRedo()
    {
        m_pending.emplace_back(RedoRequest{});
    }

    void EditorCommandHistory::ApplyPending()
    {
        if (m_pending.empty())
            return;

        // 適用中に積まれた要求は次のフレームで処理する
        auto pending = std::exchange(m_pending, {});
        for (auto& request : pending)
        {
            if (auto* entry = std::get_if<Entry>(&request))
                Execute(std::move(*entry));
            else
                MoveHistory(std::holds_alternative<UndoRequest>(request));
        }
    }

    void EditorCommandHistory::Reset()
    {
        m_pending.clear();
        m_undo.clear();
        m_redo.clear();
        m_dragId = 0;
        m_interruptedDragId = 0;
        m_status.clear();
    }

    void EditorCommandHistory::Execute(Entry entry)
    {
        // ドラッグ中の競合後は残りの入力で同じフィールドを上書きしない
        if (entry.m_dragId != 0 && entry.m_dragId == m_interruptedDragId)
            return;
        if (entry.m_dragId != 0 && entry.m_dragId == m_dragId && !m_undo.empty() &&
            m_undo.back().m_dragId == m_dragId)
        {
            // 非 0 の dragId は型付きの EnqueueFieldEdit からだけ渡される
            auto& previousEntry = m_undo.back();
            auto& previous = static_cast<SetComponentFieldCmd&>(*previousEntry.m_command);
            const auto& next = static_cast<const SetComponentFieldCmd&>(*entry.m_command);
            const auto result = previous.Continue(next);
            if (result == EditorCommandResult::Expired)
                m_interruptedDragId = m_dragId;
            ShowResult(result, previousEntry.m_name);
            if (result == EditorCommandResult::Applied && !previous.HasChange())
                m_undo.pop_back();
            return;
        }

        // 初回の適用に成功した操作だけを履歴に積む
        m_dragId = entry.m_dragId;
        const auto result = entry.m_command->Execute();
        ShowResult(result, entry.m_name);
        if (result == EditorCommandResult::Applied && entry.m_command->CanUndo())
        {
            m_redo.clear();
            m_undo.push_back(std::move(entry));
        }
        else if (result == EditorCommandResult::Expired)
            m_interruptedDragId = m_dragId;
    }

    void EditorCommandHistory::MoveHistory(bool undo)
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
        const auto result = undo ? entry.m_command->Undo() : entry.m_command->Redo();
        ShowResult(result, entry.m_name);
        if (result == EditorCommandResult::Applied)
        {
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
