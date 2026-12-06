/*=============================================================================

 File   : EditorCommands.cpp
 Desc   : 保留した World の操作を適用し、Undo／Redo の履歴を進める。

------------------------------------------------------------------------------

 Date   : 2026/11/30
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Editor/EditorCommands.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "API/ECSProcess/TransformAPI.h"
#include "Asset/AssetDB.h"
#include "Asset/AssetData.h"
#include "Asset/AssetSystem.h"
#include "Asset/Material.h"
#include "Asset/MaterialShader.h"
#include "Engine/Include/API/GameRuntimeAPI.h"
#include "Engine/Include/API/ScriptFieldValue.h"
#include "ECS/ECSSystem.h"
#include "Transform/TransformData.h"

namespace Hestia
{
    namespace
    {
        Material* FindEditableMaterial(AssetGuid guid)
        {
            const auto* database = AssetSystem::GetActiveDatabase();
            const auto* info = database ? database->FindByGuid(guid) : nullptr;
            return info && !info->m_builtin && info->m_type == AssetType::Material
                ? AssetSystem::Get(AssetSystem::Load<Material>(guid)) : nullptr;
        }

        AssetGuid GetShaderGuid(const Material& material)
        {
            const auto* shader = material.GetShader();
            return shader ? AssetSystem::GetReference(shader->GetHandle()) : AssetGuid{};
        }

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

    bool ReparentEntityCmd::ResolveEntities(const EditorCommandHistory& history)
    {
        return m_previousParent && history.ResolveEntity(m_entity) &&
            (!m_parent.IsValid() || history.ResolveEntity(m_parent)) &&
            (!m_previousParent->IsValid() || history.ResolveEntity(*m_previousParent));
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

    InstantiatePrefabCmd::InstantiatePrefabCmd(AssetGuid prefab, EntityHandle parent, EditorCommandHistory& history)
        : m_prefab(prefab), m_parent(parent), m_history(history)
    {
    }

    EditorCommandResult InstantiatePrefabCmd::Execute()
    {
        return CreateInstance(m_instance);
    }

    EditorCommandResult InstantiatePrefabCmd::Undo()
    {
        if (m_instance.empty() || !ECSSystem::GetLiveEntitySlot(m_instance.front()))
            return EditorCommandResult::Expired;

        // 配置時の順序を保持しつつ、別の Entity を巻き込まず階層全体を削除できるか確認する
        const auto current = CollectInstance(m_instance.front());
        if (!std::ranges::is_permutation(current, m_instance))
            return EditorCommandResult::Expired;

        for (const auto entity : m_instance)
            m_history.m_nextEntities.insert_or_assign(entity, EntityHandle{});
        ECSSystem::DestroyEntity(m_instance.front());
        return EditorCommandResult::Applied;
    }

    EditorCommandResult InstantiatePrefabCmd::Redo()
    {
        std::vector<EntityHandle> instance;
        const auto result = CreateInstance(instance);
        if (result != EditorCommandResult::Applied)
            return result;

        // 元の展開順で対応づけることで、後から変わった兄弟の並びに影響されない
        if (instance.size() != m_instance.size())
        {
            ECSSystem::DestroyEntity(instance.front());
            return EditorCommandResult::Expired;
        }
        for (std::size_t index = 0; index < instance.size(); ++index)
            m_history.m_nextEntities.insert_or_assign(m_instance[index], instance[index]);
        m_instance = std::move(instance);
        return EditorCommandResult::Applied;
    }

    bool InstantiatePrefabCmd::ResolveEntities(const EditorCommandHistory& history)
    {
        return !m_parent.IsValid() || history.ResolveEntity(m_parent);
    }

    EditorCommandResult InstantiatePrefabCmd::CreateInstance(std::vector<EntityHandle>& instance)
    {
        if (m_parent.IsValid() && !ECSSystem::GetLiveEntitySlot(m_parent))
            return EditorCommandResult::Expired;

        // Prefab の保存値で展開し、親がある場合もルートの Local TRS を維持する
        const auto root = ECSSystem::Instantiate(AssetSystem::Load<Prefab>(m_prefab));
        if (!root.IsValid())
            return EditorCommandResult::Rejected;
        if (m_parent.IsValid() && !TransformAPIImpl::SetParent(root, m_parent, ParentMode::KeepLocal))
        {
            ECSSystem::DestroyEntity(root);
            return EditorCommandResult::Rejected;
        }

        instance = CollectInstance(root);
        return EditorCommandResult::Applied;
    }

    std::vector<EntityHandle> InstantiatePrefabCmd::CollectInstance(EntityHandle root)
    {
        std::vector<EntityHandle> entities{ root };
        for (std::size_t index = 0; index < entities.size(); ++index)
        {
            const auto& hierarchy = *ECSSystem::GetComponent<const TransformHierarchy>(entities[index]);
            for (const auto child : hierarchy.m_children)
            {
                if (ECSSystem::GetLiveEntitySlot(child))
                    entities.push_back(child);
            }
        }
        return entities;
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

    SetMaterialPropertyCmd::SetMaterialPropertyCmd(AssetGuid material, MaterialPropertyID property,
        MaterialPropertyValue value) : m_material(material), m_property(property), m_after(std::move(value))
    {
    }

    EditorCommandResult SetMaterialPropertyCmd::Execute()
    {
        return Apply(m_after, nullptr);
    }

    EditorCommandResult SetMaterialPropertyCmd::Undo()
    {
        return m_before ? Apply(*m_before, &m_after) : EditorCommandResult::Rejected;
    }

    EditorCommandResult SetMaterialPropertyCmd::Redo()
    {
        return m_before ? Apply(m_after, &*m_before) : EditorCommandResult::Rejected;
    }

    EditorCommandResult SetMaterialPropertyCmd::Apply(const MaterialPropertyValue& value,
        const MaterialPropertyValue* expected)
    {
        // Shader が替わった履歴や、別の処理が更新した値を上書きしない
        auto* material = FindEditableMaterial(m_material);
        if (!material || (expected && GetShaderGuid(*material) != m_shader))
            return EditorCommandResult::Expired;
        const auto* current = material->FindPropertyValue(m_property);
        if (!current || current->index() != value.index())
            return expected ? EditorCommandResult::Expired : EditorCommandResult::Rejected;
        if (expected && !Material::PropertyValuesEqual(*current, *expected))
            return EditorCommandResult::Expired;
        if (Material::PropertyValuesEqual(*current, value))
            return EditorCommandResult::NoChange;

        // 最初の実値を残し、キャッシュ更新は Material の Setter に委ねる
        if (!m_before)
        {
            m_before = *current;
            m_shader = GetShaderGuid(*material);
        }
        return material->SetProperty(m_property, value) ? EditorCommandResult::Applied : EditorCommandResult::Rejected;
    }

    EditorCommandResult SetMaterialPropertyCmd::Continue(const SetMaterialPropertyCmd& next)
    {
        if (m_material != next.m_material || m_property != next.m_property)
            return EditorCommandResult::Expired;
        const auto result = Apply(next.m_after, &m_after);
        if (result == EditorCommandResult::Applied)
            m_after = next.m_after;
        return result;
    }

    bool SetMaterialPropertyCmd::HasChange() const
    {
        return m_before && !Material::PropertyValuesEqual(*m_before, m_after);
    }

    SetMaterialShaderCmd::SetMaterialShaderCmd(AssetGuid material, AssetGuid shader)
        : m_material(material), m_after(shader)
    {
    }

    EditorCommandResult SetMaterialShaderCmd::Execute()
    {
        // 新しい Shader にない Property も、旧 Shader の宣言順で保存する
        auto* material = FindEditableMaterial(m_material);
        if (!material)
            return EditorCommandResult::Expired;
        m_before = GetShaderGuid(*material);
        if (m_before == m_after)
            return EditorCommandResult::NoChange;
        if (!m_before)
            return EditorCommandResult::Rejected;
        m_previousValues = material->m_values;
        return Apply(m_after, m_before, false);
    }

    EditorCommandResult SetMaterialShaderCmd::Undo()
    {
        return Apply(m_before, m_after, true);
    }

    EditorCommandResult SetMaterialShaderCmd::Redo()
    {
        return Apply(m_after, m_before, false);
    }

    EditorCommandResult SetMaterialShaderCmd::Apply(AssetGuid target, AssetGuid expected, bool restore)
    {
        auto* material = FindEditableMaterial(m_material);
        if (!material || GetShaderGuid(*material) != expected)
            return EditorCommandResult::Expired;
        const auto* info = AssetSystem::GetActiveDatabase()->FindByGuid(target);
        if (!info || info->m_type != AssetType::MaterialShader)
            return EditorCommandResult::Expired;
        auto* shader = AssetSystem::Get(AssetSystem::Load<MaterialShader>(target));
        if (!shader)
            return EditorCommandResult::Rejected;

        // 復元に必要な型が揃っていることを差し替え前に確認する
        const auto properties = shader->GetProperties();
        if (restore)
        {
            if (properties.size() != m_previousValues.size())
                return EditorCommandResult::Expired;
            for (std::size_t index = 0; index < properties.size(); ++index)
            {
                if (properties[index].m_defaultValue.index() != m_previousValues[index].index())
                    return EditorCommandResult::Expired;
            }
        }
        material->SetShader(shader);
        if (restore)
        {
            for (std::size_t index = 0; index < properties.size(); ++index)
                material->SetProperty(Material::MakePropertyID(properties[index].m_name), m_previousValues[index]);
        }
        return EditorCommandResult::Applied;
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
        const auto result = undo ? entry.m_command->Undo() :
            (entry.m_command->ResolveEntities(*this) ? entry.m_command->Redo() : EditorCommandResult::Expired);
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
