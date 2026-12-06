/*=============================================================================

 File   : EntityEditCommands.cpp
 Desc   : Entity の値と Component、Script の編集を扱う

------------------------------------------------------------------------------

 Date   : 2026/12/06
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Editor/Command/EntityEditCommands.h"

#include <cmath>
#include <utility>

#include "ECS/ECSSystem.h"
#include "Editor/Command/EditorCommandHistory.h"
#include "Engine/Include/API/GameRuntimeAPI.h"
#include "Engine/Include/API/ScriptFieldValue.h"
#include "Utility/Include/Math/Quaternion.h"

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

    bool SetComponentFieldCmd::ResolveEntities(const EditorCommandHistory& history)
    {
        return history.ResolveEntity(m_entity);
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

    bool SetScriptFieldCmd::ResolveEntities(const EditorCommandHistory& history)
    {
        return history.ResolveEntity(m_entity);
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

    bool SetEntityActiveCmd::ResolveEntities(const EditorCommandHistory& history)
    {
        return history.ResolveEntity(m_entity);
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

    AddProcessCmd::AddProcessCmd(EntityHandle entity, ProcessHandle process)
        : m_entity(entity), m_process(process)
    {
    }

    EditorCommandResult AddProcessCmd::Execute()
    {
        auto added = ECSSystem::AddEditorProcess(m_entity, m_process);
        if (!added)
            return EditorCommandResult::Rejected;
        if (added->empty())
            return EditorCommandResult::NoChange;

        m_added = std::move(*added);
        return EditorCommandResult::Applied;
    }

    EditorCommandResult AddProcessCmd::Undo()
    {
        if (m_added.empty())
            return EditorCommandResult::Rejected;
        return ECSSystem::RemoveEditorComponents(m_entity, m_added) ?
            EditorCommandResult::Applied : EditorCommandResult::Expired;
    }

    EditorCommandResult AddProcessCmd::Redo()
    {
        const auto result = Execute();
        return result == EditorCommandResult::NoChange ? EditorCommandResult::Expired : result;
    }

    bool AddProcessCmd::ResolveEntities(const EditorCommandHistory& history)
    {
        return history.ResolveEntity(m_entity);
    }

    AddScriptCmd::AddScriptCmd(const GameRuntimeAPI& api, void* runtime, EntityHandle entity, AssetGuid script)
        : m_api(api), m_runtime(runtime), m_entity(entity), m_script(script)
    {
    }

    EditorCommandResult AddScriptCmd::Execute()
    {
        if (!ECSSystem::GetLiveEntitySlot(m_entity))
            return EditorCommandResult::Expired;

        // Scene と同じ生成経路を使い、開始通知は Play 開始まで送らない
        return m_api.AttachSceneScript(m_runtime, m_entity, m_script) == SceneScriptResult::Attached ?
            EditorCommandResult::Applied : EditorCommandResult::Rejected;
    }

    EditorCommandResult AddScriptCmd::Undo()
    {
        return ECSSystem::GetLiveEntitySlot(m_entity) && m_api.DetachSceneScript(m_runtime, m_entity, m_script) ?
            EditorCommandResult::Applied : EditorCommandResult::Expired;
    }

    EditorCommandResult AddScriptCmd::Redo()
    {
        return Execute();
    }

    bool AddScriptCmd::ResolveEntities(const EditorCommandHistory& history)
    {
        return history.ResolveEntity(m_entity);
    }
}
