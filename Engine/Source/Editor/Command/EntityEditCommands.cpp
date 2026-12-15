/*=============================================================================

 File   : EntityEditCommands.cpp
 Desc   : Entity の値と Component、Script の編集を扱う

------------------------------------------------------------------------------

 Date   : 2026/12/06
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Editor/Command/EntityEditCommands.h"

#include <algorithm>
#include <functional>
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

    SetEntityStaticCmd::SetEntityStaticCmd(EntityHandle entity, bool isStatic)
        : m_entity(entity), m_after(isStatic)
    {
    }

    EditorCommandResult SetEntityStaticCmd::Execute()
    {
        if (!ECSSystem::GetLiveEntitySlot(m_entity))
            return EditorCommandResult::Expired;

        // 元から同じ値だったEntityは履歴に含めず、Undoで維持する
        if (!ECSSystem::SetStatic(ECSSystem::s_instance->m_world, m_entity, m_after, &m_changed))
            return EditorCommandResult::Rejected;
        return m_changed.empty() ? EditorCommandResult::NoChange : EditorCommandResult::Applied;
    }

    EditorCommandResult SetEntityStaticCmd::Undo()
    {
        return Apply(!m_after);
    }

    EditorCommandResult SetEntityStaticCmd::Redo()
    {
        return Apply(m_after);
    }

    bool SetEntityStaticCmd::ResolveEntities(const EditorCommandHistory& history)
    {
        return history.ResolveEntity(m_entity) && std::ranges::all_of(m_changed, [&](EntityHandle& entity)
        {
            return history.ResolveEntity(entity);
        });
    }

    EditorCommandResult SetEntityStaticCmd::Apply(bool isStatic)
    {
        if (m_changed.empty())
            return EditorCommandResult::Rejected;
        if (!ECSSystem::GetLiveEntitySlot(m_entity))
            return EditorCommandResult::Expired;

        // 記録した差分だけを再適用し、別の変更で不変条件が崩れる場合は失効する
        return ECSSystem::ApplyStaticChanges(ECSSystem::s_instance->m_world, m_changed, isStatic) ?
            EditorCommandResult::Applied : EditorCommandResult::Expired;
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

    RemoveProcessCmd::RemoveProcessCmd(EntityHandle entity, ProcessHandle process)
        : m_entity(entity), m_process(process)
    {
    }

    EditorCommandResult RemoveProcessCmd::Execute()
    {
        return Remove(false);
    }

    EditorCommandResult RemoveProcessCmd::Undo()
    {
        return ECSSystem::RestoreEditorComponents(m_entity, m_removed) ?
            EditorCommandResult::Applied : EditorCommandResult::Expired;
    }

    EditorCommandResult RemoveProcessCmd::Redo()
    {
        return Remove(true);
    }

    bool RemoveProcessCmd::ResolveEntities(const EditorCommandHistory& history)
    {
        return history.ResolveEntity(m_entity);
    }

    EditorCommandResult RemoveProcessCmd::Remove(bool redo)
    {
        // 描画後に共有関係が変わっていても、他の Process が使う Component は取り除かない
        const auto plan = ECSSystem::GetEditorProcessRemoval(m_entity, m_process);
        if (plan.m_status == EditorProcessRemoval::Status::Unavailable)
            return EditorCommandResult::Expired;
        if (plan.m_status != EditorProcessRemoval::Status::Available)
            return redo ? EditorCommandResult::Expired : EditorCommandResult::Rejected;
        if (redo && !std::ranges::equal(plan.m_types, m_removed, {}, std::identity{}, &ComponentSnapshot::m_type))
            return EditorCommandResult::Expired;

        // Component のコピーを揃えてから削除し、成功時だけ次の Undo 用に保存する
        auto snapshots = ECSSystem::CaptureEditorComponents(m_entity, plan.m_types);
        if (!snapshots || !ECSSystem::RemoveEditorComponents(m_entity, plan.m_types))
            return EditorCommandResult::Rejected;
        m_removed = std::move(*snapshots);
        return EditorCommandResult::Applied;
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

    RemoveScriptCmd::RemoveScriptCmd(const GameRuntimeAPI& api, void* runtime, EntityHandle entity, AssetGuid script)
        : m_api(api), m_runtime(runtime), m_entity(entity), m_script(script)
    {
    }

    EditorCommandResult RemoveScriptCmd::Execute()
    {
        if (!ECSSystem::GetLiveEntitySlot(m_entity))
            return EditorCommandResult::Expired;

        // 非表示のフィールドも含めて値をコピーし、visitor の借用期間外へ持ち出す
        struct Capture
        {
            AssetGuid m_guid;
            std::optional<SerializedScript> m_result;
        } capture{ m_script, std::nullopt };
        const auto collect = [](void* context, EntityHandle, AssetGuid guid, std::string_view,
            const ScriptFieldValue* fields, std::size_t count)
        {
            auto& state = *static_cast<Capture*>(context);
            if (guid != state.m_guid)
                return;

            auto& saved = state.m_result.emplace(guid);
            for (std::size_t index = 0; index < count; ++index)
                saved.m_fields.emplace(fields[index].m_name, fields[index].m_value);
        };
        if (!m_api.QueryAttachedScripts(m_runtime, &m_entity, 1, ScriptQueryMode::All, &capture, collect))
            return EditorCommandResult::Rejected;
        if (!capture.m_result || !m_api.DetachSceneScript(m_runtime, m_entity, m_script))
            return EditorCommandResult::Expired;

        m_removed = std::move(capture.m_result);
        return EditorCommandResult::Applied;
    }

    EditorCommandResult RemoveScriptCmd::Undo()
    {
        if (!m_removed || !ECSSystem::GetLiveEntitySlot(m_entity))
            return EditorCommandResult::Expired;
        if (m_api.AttachSceneScript(m_runtime, m_entity, m_script) != SceneScriptResult::Attached)
            return EditorCommandResult::Rejected;

        // 追加待ちの Script へ書き込み、復元できない場合は追加予約を取り消す
        for (const auto& [name, value] : m_removed->m_fields)
        {
            if (!m_api.WriteScriptField(m_runtime, m_entity, m_script, name, value))
            {
                m_api.DetachSceneScript(m_runtime, m_entity, m_script);
                return EditorCommandResult::Rejected;
            }
        }
        return EditorCommandResult::Applied;
    }

    EditorCommandResult RemoveScriptCmd::Redo()
    {
        if (!m_removed || !ECSSystem::GetLiveEntitySlot(m_entity))
            return EditorCommandResult::Expired;

        // 同じフレームの Undo で追加待ちになった Script も名前で照会する
        const auto collect = [](void* context, const ScriptFieldValue& field)
        {
            *static_cast<SerializedValue*>(context) = field.m_value;
        };
        for (const auto& [name, value] : m_removed->m_fields)
        {
            SerializedValue current;
            if (!m_api.ReadScriptField(m_runtime, m_entity, m_script, name, &current, collect) || current != value)
                return EditorCommandResult::Expired;
        }
        return m_api.DetachSceneScript(m_runtime, m_entity, m_script) ?
            EditorCommandResult::Applied : EditorCommandResult::Expired;
    }

    bool RemoveScriptCmd::ResolveEntities(const EditorCommandHistory& history)
    {
        return history.ResolveEntity(m_entity);
    }
}
