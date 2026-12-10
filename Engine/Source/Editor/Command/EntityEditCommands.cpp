/*=============================================================================

 File   : EntityEditCommands.cpp
 Desc   : Entity の値と Component、Script の編集を扱う

------------------------------------------------------------------------------

 Date   : 2026/12/06
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Editor/Command/EntityEditCommands.h"

#include <utility>

#include "ECS/ECSSystem.h"
#include "Editor/Command/EditorCommandHistory.h"
#include "Engine/Include/API/GameRuntimeAPI.h"
#include "Engine/Include/API/ScriptFieldValue.h"
#include "Utility/Include/Math/Quaternion.h"

namespace Hestia
{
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
