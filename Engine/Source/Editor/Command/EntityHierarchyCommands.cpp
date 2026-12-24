/*=============================================================================

 File   : EntityHierarchyCommands.cpp
 Desc   : Entity 階層の作成、接続、複製、削除を扱う

------------------------------------------------------------------------------

 Date   : 2026/12/06
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Editor/Command/EntityHierarchyCommands.h"

#include <algorithm>
#include <unordered_set>
#include <utility>

#include "Asset/AssetData.h"
#include "Asset/AssetSystem.h"
#include "ECS/Component.h"
#include "ECS/ECSSystem.h"
#include "Serialize/EntitySnapshot.h"
#include "Editor/Command/EditorCommandHistory.h"
#include "ECSProcess/Rendering/DirectionalLightProcess.h"
#include "ECSComponents/Rendering/Volume.h"
#include "Scene/SceneSystem.h"
#include "ECSProcess/Transform/EntityHierarchy.h"
#include "ECSProcess/Transform/TransformProcess.h"
#include "ECSComponents/Transform/TransformData.h"
#include "ECSComponents/UI/UIData.h"
#include "ECSProcess/UI/UIProcess.h"

namespace Hestia
{
    std::optional<EntityHierarchyEdit> EntityHierarchyEdit::Capture(std::span<const EntityHandle> roots)
    {
        auto data = SceneSystem::CaptureEntityHierarchies(roots);
        if (!data)
            return std::nullopt;

        // 重複除去後のルート順で配置先を保持し、子孫は構築と同じ順で記録する
        EntityHierarchyEdit edit;
        edit.data = std::move(*data);
        const auto collect = [&](this const auto& self, const SerializedEntity& node) -> void
        {
            edit.instances.entities.push_back(node.source);
            for (const auto& child : node.children)
                self(child);
        };
        for (const auto& root : edit.data)
        {
            edit.instances.roots.push_back(root.source);
            edit.parents.push_back(EntityHierarchy::GetParent(root.source));
            collect(root);
        }
        return edit;
    }

    EditorCommandResult EntityHierarchyEdit::Restore(EditorCommandHistory& history, const GameRuntimeAPI& api, void* runtime)
    {
        for (auto& parent : parents)
        {
            if (parent.IsValid() && !history.ResolveEntity(parent))
                return EditorCommandResult::Expired;
        }

        auto restored = SceneSystem::InstantiateEntityHierarchies(data, parents, api, runtime);
        if (!restored)
            return EditorCommandResult::Rejected;

        // 初回の複製・貼り付けには、差し替える旧実体がない
        if (!instances.entities.empty())
            history.RecordRecreatedEntities(instances.entities, restored->entities);
        instances = std::move(*restored);
        return EditorCommandResult::Applied;
    }

    EditorCommandResult EntityHierarchyEdit::Destroy(EditorCommandHistory& history)
    {
        // 全 Handle を先に解決し、後から加わった Entity を巻き込まずに削除できるか確認する
        if (instances.roots.empty())
            return EditorCommandResult::Expired;
        std::unordered_set<EntityHandle, EntityHandleHash> expected;
        for (auto& entity : instances.entities)
        {
            if (!history.ResolveEntity(entity))
                return EditorCommandResult::Expired;
            expected.insert(entity);
        }
        for (auto& root : instances.roots)
        {
            if (!history.ResolveEntity(root))
                return EditorCommandResult::Expired;
            for (const auto entity : EntityHierarchy::GetAllHierarchy(root))
            {
                if (!expected.erase(entity))
                    return EditorCommandResult::Expired;
            }
        }
        if (!expected.empty())
            return EditorCommandResult::Expired;

        history.RememberEntities(instances.entities);
        for (const auto root : instances.roots)
            ECSSystem::DestroyEntity(root);
        return EditorCommandResult::Applied;
    }

    CreateEntityCmd::CreateEntityCmd(EntityHandle parent, EditorCommandHistory& history, EntityCreated onCreated,
        EditorEntityKind kind)
        : m_parent(parent), m_history(history), m_onCreated(std::move(onCreated)), m_kind(kind)
    {
    }

    EditorCommandResult CreateEntityCmd::Execute()
    {
        const auto result = Create();
        if (result == EditorCommandResult::Applied && m_onCreated)
            m_onCreated(m_created);
        return result;
    }

    EditorCommandResult CreateEntityCmd::Undo()
    {
        if (!m_history.ResolveEntity(m_created) || EntityHierarchy::GetAllHierarchy(m_created).size() != 1)
            return EditorCommandResult::Expired;
        m_history.RememberEntities(std::span{ &m_created, 1 });
        ECSSystem::DestroyEntity(m_created);
        return EditorCommandResult::Applied;
    }

    EditorCommandResult CreateEntityCmd::Redo()
    {
        const auto previous = m_created;
        const auto result = Create();
        if (result == EditorCommandResult::Applied)
            m_history.RecordRecreatedEntities(std::span{ &previous, 1 }, std::span{ &m_created, 1 });
        return result;
    }

    EditorCommandResult CreateEntityCmd::Create()
    {
        if (m_parent.IsValid() && !m_history.ResolveEntity(m_parent))
            return EditorCommandResult::Expired;

        EntityHandle created;
        switch (m_kind)
        {
        case EditorEntityKind::Empty: created = ECSSystem::CreateEntity(); break;
        case EditorEntityKind::Canvas: created = UITransformProcess::CreateCanvas(); break;
        case EditorEntityKind::UI: created = UITransformProcess::CreateUI(m_parent); break;
        case EditorEntityKind::UIImage: created = UITransformProcess::CreateUIImage(m_parent); break;
        case EditorEntityKind::DirectionalLight:
            created = ECSSystem::CreateEntity<Transform, TransformCache, DirectionalLight>();
            break;
        case EditorEntityKind::Volume: created = ECSSystem::CreateEntity<Volume>(); break;
        }
        if (!created.IsValid())
            return EditorCommandResult::Rejected;
        if (m_kind == EditorEntityKind::Empty && m_parent.IsValid() &&
            !TransformProcess::SetParent(created, m_parent, ParentMode::KeepLocal))
        {
            ECSSystem::DestroyEntity(created);
            return EditorCommandResult::Rejected;
        }

        // 既定の名前は Slot によって変わるため、初回の名前を Redo でも使う
        auto& name = ECSSystem::GetComponent<Name>(created)->value;
        if (m_name)
            name = *m_name;
        else
        {
            if (m_kind == EditorEntityKind::DirectionalLight)
                name = "Directional Light";
            else if (m_kind == EditorEntityKind::Volume)
                name = "Volume";
            m_name = name;
        }
        m_created = created;
        return EditorCommandResult::Applied;
    }

    ReparentEntityCmd::ReparentEntityCmd(EntityHandle entity, EntityHandle parent)
        : m_entity(entity), m_parent(parent)
    {
    }

    EditorCommandResult ReparentEntityCmd::Execute()
    {
        // 現在の親を記録し、3D は World TRS、UI は設定値を維持する
        const auto previousParent = ReadParent();
        if (!previousParent)
            return EditorCommandResult::Expired;
        if (*previousParent == m_parent)
            return EditorCommandResult::NoChange;

        // Dynamic親への移動でタグを失うEntityだけを記録する
        if (m_parent.IsValid() && !ECSSystem::HasComponent<StaticTag>(m_parent) && ECSSystem::HasComponent<StaticTag>(m_entity))
        {
            m_clearedStatic = TransformProcess::CollectStaticChanges(m_entity, false);
        }

        const auto* uiTransform = ECSSystem::GetComponent<UITransform>(m_entity);
        const bool reparented = uiTransform ? UITransformProcess::SetParent(m_entity, m_parent) :
            TransformProcess::SetParent(m_entity, m_parent, ParentMode::KeepWorld);
        if (!reparented)
            return EditorCommandResult::Rejected;

        m_previousParent = previousParent;
        return EditorCommandResult::Applied;
    }

    EditorCommandResult ReparentEntityCmd::Undo()
    {
        if (!m_previousParent)
            return EditorCommandResult::Rejected;
        if (!m_clearedStatic.empty() && m_previousParent->IsValid() && !ECSSystem::HasComponent<StaticTag>(*m_previousParent))
            return EditorCommandResult::Expired;

        const auto result = RestoreParent(m_parent, *m_previousParent);
        if (result != EditorCommandResult::Applied || m_clearedStatic.empty())
            return result;

        // 元のStatic親へ戻してから、移動で解除されたタグだけを復元する
        if (TransformProcess::ApplyStaticChanges(m_clearedStatic, true))
            return EditorCommandResult::Applied;

        RestoreParent(*m_previousParent, m_parent);
        return EditorCommandResult::Expired;
    }

    EditorCommandResult ReparentEntityCmd::Redo()
    {
        if (!m_previousParent)
            return EditorCommandResult::Rejected;
        // 移動先や部分木のStatic状態が変わった場合は、記録外のタグ解除を行わない
        if (m_parent.IsValid() && !ECSSystem::HasComponent<StaticTag>(m_parent) && ECSSystem::HasComponent<StaticTag>(m_entity))
        {
            const auto cleared = TransformProcess::CollectStaticChanges(m_entity, false);
            if (!std::ranges::is_permutation(cleared, m_clearedStatic))
                return EditorCommandResult::Expired;
        }
        else if (!m_clearedStatic.empty())
            return EditorCommandResult::Expired;

        return RestoreParent(*m_previousParent, m_parent);
    }

    bool ReparentEntityCmd::ResolveEntities(const EditorCommandHistory& history)
    {
        return m_previousParent && history.ResolveEntity(m_entity) &&
            (!m_parent.IsValid() || history.ResolveEntity(m_parent)) &&
            (!m_previousParent->IsValid() || history.ResolveEntity(*m_previousParent)) &&
            std::ranges::all_of(m_clearedStatic, [&](EntityHandle& entity) { return history.ResolveEntity(entity); });
    }

    std::optional<EntityHandle> ReparentEntityCmd::ReadParent() const
    {
        if (ECSSystem::GetLiveEntitySlot(m_entity) == nullptr)
            return std::nullopt;

        return EntityHierarchy::GetParent(m_entity);
    }

    EditorCommandResult ReparentEntityCmd::RestoreParent(EntityHandle expected, EntityHandle parent)
    {
        // ゲーム側で親が変わった場合や、復元先の親が消えた場合は履歴を失効させる
        if (ReadParent() != expected)
            return EditorCommandResult::Expired;
        if (parent.IsValid() && ECSSystem::GetLiveEntitySlot(parent) == nullptr)
            return EditorCommandResult::Expired;

        // 3D は World TRS、UI は Position と Rotation などの設定値を維持する
        const auto* uiTransform = ECSSystem::GetComponent<UITransform>(m_entity);
        const bool reparented = uiTransform ? UITransformProcess::SetParent(m_entity, parent) :
            TransformProcess::SetParent(m_entity, parent, ParentMode::KeepWorld);
        return reparented ?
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
        const auto current = EntityHierarchy::GetAllHierarchy(m_instance.front());
        if (!std::ranges::is_permutation(current, m_instance))
            return EditorCommandResult::Expired;

        m_history.RememberEntities(m_instance);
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
        m_history.RecordRecreatedEntities(m_instance, instance);
        m_instance = std::move(instance);
        return EditorCommandResult::Applied;
    }

    bool InstantiatePrefabCmd::ResolveEntities(const EditorCommandHistory& history)
    {
        return !m_parent.IsValid() || history.ResolveEntity(m_parent);
    }

    bool InstantiatePrefabCmd::ResolveUndoEntities(const EditorCommandHistory& history)
    {
        return std::ranges::all_of(m_instance, [&](EntityHandle& entity) { return history.ResolveEntity(entity); });
    }

    EditorCommandResult InstantiatePrefabCmd::CreateInstance(std::vector<EntityHandle>& instance)
    {
        if (m_parent.IsValid() && !ECSSystem::GetLiveEntitySlot(m_parent))
            return EditorCommandResult::Expired;

        // Prefab の保存値で展開し、親がある場合もルートの Local TRS を維持する
        const auto root = EntitySnapshot::Instantiate(AssetSystem::Load<Prefab>(m_prefab));
        if (!root.IsValid())
            return EditorCommandResult::Rejected;
        if (m_parent.IsValid() && !TransformProcess::SetParent(root, m_parent, ParentMode::KeepLocal))
        {
            ECSSystem::DestroyEntity(root);
            return EditorCommandResult::Rejected;
        }

        instance = EntityHierarchy::GetAllHierarchy(root);
        return EditorCommandResult::Applied;
    }

    DuplicateEntitiesCmd::DuplicateEntitiesCmd(std::vector<EntityHandle> roots, EditorCommandHistory& history,
        const GameRuntimeAPI& api, void* runtime, EntityCreated onCreated)
        : m_roots(std::move(roots)), m_history(history), m_api(api), m_runtime(runtime), m_onCreated(std::move(onCreated))
    {
    }

    EditorCommandResult DuplicateEntitiesCmd::Execute()
    {
        if (m_roots.empty())
            return EditorCommandResult::NoChange;
        auto edit = EntityHierarchyEdit::Capture(m_roots);
        if (!edit)
            return EditorCommandResult::Expired;

        // 初回は元の Handle を残したまま、複製側の実体を新しく作る
        m_edit = std::move(*edit);
        m_edit.instances = {};
        const auto result = m_edit.Restore(m_history, m_api, m_runtime);
        if (result == EditorCommandResult::Applied && m_onCreated)
            m_onCreated(m_edit.instances.roots.front());
        return result;
    }

    EditorCommandResult DuplicateEntitiesCmd::Undo()
    {
        return m_edit.Destroy(m_history);
    }

    EditorCommandResult DuplicateEntitiesCmd::Redo()
    {
        return m_edit.Restore(m_history, m_api, m_runtime);
    }

    PasteEntitiesCmd::PasteEntitiesCmd(std::vector<SerializedEntity> data, EntityHandle parent, EditorCommandHistory& history,
        const GameRuntimeAPI& api, void* runtime, EntityCreated onCreated)
        : m_history(history), m_api(api), m_runtime(runtime), m_onCreated(std::move(onCreated))
    {
        m_edit.parents.assign(data.size(), parent);
        m_edit.data = std::move(data);
    }

    EditorCommandResult PasteEntitiesCmd::Execute()
    {
        if (m_edit.data.empty())
            return EditorCommandResult::NoChange;
        const auto result = m_edit.Restore(m_history, m_api, m_runtime);
        if (result == EditorCommandResult::Applied && m_onCreated)
            m_onCreated(m_edit.instances.roots.front());
        return result;
    }

    EditorCommandResult PasteEntitiesCmd::Undo()
    {
        return m_edit.Destroy(m_history);
    }

    EditorCommandResult PasteEntitiesCmd::Redo()
    {
        return m_edit.Restore(m_history, m_api, m_runtime);
    }

    DeleteEntitiesCmd::DeleteEntitiesCmd(std::vector<EntityHandle> roots, EditorCommandHistory& history,
        const GameRuntimeAPI& api, void* runtime)
        : m_roots(std::move(roots)), m_history(history), m_api(api), m_runtime(runtime)
    {
    }

    EditorCommandResult DeleteEntitiesCmd::Execute()
    {
        if (m_roots.empty())
            return EditorCommandResult::NoChange;
        auto edit = EntityHierarchyEdit::Capture(m_roots);
        if (!edit)
            return EditorCommandResult::Expired;

        m_edit = std::move(*edit);
        return m_edit.Destroy(m_history);
    }

    EditorCommandResult DeleteEntitiesCmd::Undo()
    {
        return m_edit.Restore(m_history, m_api, m_runtime);
    }

    EditorCommandResult DeleteEntitiesCmd::Redo()
    {
        return m_edit.Destroy(m_history);
    }
}
