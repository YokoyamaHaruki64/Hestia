/*=============================================================================

 File   : EntityHierarchy.cpp
 Desc   : TransformHierarchyの親子関係を操作・走査する

------------------------------------------------------------------------------

 Date   : 2026/12/07
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Transform/EntityHierarchy.h"

#include <algorithm>
#include <array>

#include "ECS/Component.h"
#include "ECS/ECSSystem.h"
#include "ECS/ECSWorld.h"

namespace Hestia
{
    EntityHandle EntityHierarchy::GetParent(EntityHandle entity)
    {
        ECSSystem* system = ECSSystem::s_instance;
        if (system == nullptr || !system->m_isInitialized)
            return {};

        return GetParent(system->m_world, entity);
    }

    EntityHandle EntityHierarchy::GetParent(ECSWorld& world, EntityHandle entity)
    {
        const Entity* liveEntity = world.GetEntity(entity);
        const auto* hierarchy = liveEntity != nullptr && !liveEntity->IsDestroy()
            ? world.GetComponent<const TransformHierarchy>(entity) : nullptr;
        return hierarchy != nullptr ? hierarchy->parent : EntityHandle{};
    }

    std::span<const EntityHandle> EntityHierarchy::GetChildren(EntityHandle entity)
    {
        ECSSystem* system = ECSSystem::s_instance;
        if (system == nullptr || !system->m_isInitialized)
            return {};

        const Entity* liveEntity = system->m_world.GetEntity(entity);
        const auto* hierarchy = liveEntity != nullptr && !liveEntity->IsDestroy()
            ? system->m_world.GetComponent<const TransformHierarchy>(entity) : nullptr;
        return hierarchy != nullptr ? std::span<const EntityHandle>(hierarchy->children) :
            std::span<const EntityHandle>{};
    }

    std::vector<EntityHandle> EntityHierarchy::GetAllHierarchy(EntityHandle root)
    {
        return GetAllHierarchy(std::span{ &root, 1 });
    }

    std::vector<EntityHandle> EntityHierarchy::GetAllHierarchy(std::span<const EntityHandle> roots)
    {
        ECSSystem* system = ECSSystem::s_instance;
        if (system == nullptr || !system->m_isInitialized)
            return {};
        return GetAllHierarchy(system->m_world, roots);
    }

    std::vector<EntityHandle> EntityHierarchy::GetAllHierarchy(ECSWorld& world, std::span<const EntityHandle> roots)
    {
        // PrefabのUndo/Redoで旧Handleと対応付けられるよう、登録順で幅優先に辿る
        std::vector<EntityHandle> entities;
        const auto appendLive = [&](EntityHandle handle)
        {
            const Entity* entity = world.GetEntity(handle);
            if (entity != nullptr && !entity->IsDestroy() &&
                world.GetComponent<const TransformHierarchy>(handle) != nullptr)
                entities.push_back(handle);
        };
        for (const auto root : roots)
            appendLive(root);

        // 結果配列をqueueとして使い、追加された子を順に展開する
        for (std::size_t index = 0; index < entities.size(); ++index)
        {
            const auto* hierarchy = world.GetComponent<const TransformHierarchy>(entities[index]);
            for (const auto child : hierarchy->children)
                appendLive(child);
        }
        return entities;
    }

    void EntityHierarchy::CollectRoots(std::vector<EntityHandle>& roots,
        std::vector<EntityHandle>* entities)
    {
        const auto* registry = ECSSystem::GetRegistry();
        if (registry == nullptr)
            return;

        // Chunkの列を直接読み、Scene保存に必要な全Handleも同じ走査で集める
        const std::array required{ *registry->GetId<TransformHierarchy>() };
        for (const auto* archetype : ECSSystem::QueryArchetypes(required))
        {
            const auto column = archetype->FindColumn(required.front());
            for (std::size_t index = 0; index < archetype->GetChunkCount(); ++index)
            {
                const auto& chunk = archetype->GetChunk(index);
                const auto rows = chunk.GetEntities();
                for (std::size_t row = 0; row < rows.size(); ++row)
                {
                    if (rows[row].IsDestroy())
                        continue;
                    const auto handle = rows[row].GetHandle();
                    const auto* hierarchy = static_cast<const TransformHierarchy*>(chunk.GetElement(column, row));
                    if (!hierarchy->parent.IsValid())
                        roots.push_back(handle);
                    if (entities != nullptr)
                        entities->push_back(handle);
                }
            }
        }
    }

    bool EntityHierarchy::PrepareParentChange(ECSWorld& world, EntityHandle entity, EntityHandle parent)
    {
        // 自身と親の実体・共通Componentを確かめる
        const Entity* childEntity = world.GetEntity(entity);
        auto* childHierarchy = childEntity != nullptr && !childEntity->IsDestroy()
            ? world.GetComponent<TransformHierarchy>(entity) : nullptr;
        if (childHierarchy == nullptr || (!parent.IsValid() && parent != EntityHandle{}))
            return false;

        TransformHierarchy* parentHierarchy = nullptr;
        if (parent.IsValid())
        {
            const Entity* parentEntity = world.GetEntity(parent);
            parentHierarchy = parentEntity != nullptr && !parentEntity->IsDestroy()
                ? world.GetComponent<TransformHierarchy>(parent) : nullptr;
            if (parentHierarchy == nullptr || parent == entity)
                return false;
        }

        // 親が変わらない場合は確定処理も不要
        if (childHierarchy->parent == parent)
            return true;

        // 新しい親の祖先に自身があれば循環する
        for (auto ancestor = parent; ancestor.IsValid(); ancestor = GetParent(world, ancestor))
        {
            if (ancestor == entity)
                return false;
        }

        // 親変更の確定時にメモリ確保が起きないよう子一覧の容量を先に確保する
        if (parentHierarchy != nullptr)
            parentHierarchy->children.reserve(parentHierarchy->children.size() + 1);
        return true;
    }

    bool EntityHierarchy::SetParent(ECSWorld& world, EntityHandle entity, EntityHandle parent)
    {
        if (!PrepareParentChange(world, entity, parent))
            return false;

        return CommitParentChange(world, entity, parent);
    }

    bool EntityHierarchy::CommitParentChange(ECSWorld& world, EntityHandle entity, EntityHandle parent)
    {
        // Dynamicな親に接続する前に、移動する部分木のStaticTagを解除する
        if (parent.IsValid() && world.HasTag<StaticTag>(entity) &&
            !world.HasTag<StaticTag>(parent) && !ECSSystem::SetStatic(world, entity, false))
            return false;

        // StaticTag解除で列が移動し得るため、LinkParentはHandleから引き直す
        LinkParent(world, entity, parent);
        return true;
    }

    void EntityHierarchy::LinkParent(ECSWorld& world, EntityHandle entity, EntityHandle parent)
    {
        auto& hierarchy = *world.GetComponent<TransformHierarchy>(entity);
        if (hierarchy.parent == parent)
            return;

        // 旧親から外して新親へ加え、最後に子の親Handleを確定する
        if (hierarchy.parent.IsValid())
            UnlinkFromParent(world, entity, hierarchy.parent);
        if (parent.IsValid())
            world.GetComponent<TransformHierarchy>(parent)->children.push_back(entity);
        hierarchy.parent = parent;
    }

    void EntityHierarchy::UnlinkFromParent(ECSWorld& world, EntityHandle entity, EntityHandle parent)
    {
        auto* hierarchy = world.GetComponent<TransformHierarchy>(parent);
        if (hierarchy != nullptr)
            std::erase(hierarchy->children, entity);
    }

    void EntityHierarchy::UnlinkDestroyed(ECSWorld& world, std::span<const EntityHandle> entities)
    {
        // 破棄予定の親子も参照できる間に、Handleを親の子一覧から外す
        for (const auto entity : entities)
        {
            const auto* hierarchy = world.GetComponent<const TransformHierarchy>(entity);
            if (hierarchy != nullptr && hierarchy->parent.IsValid())
                UnlinkFromParent(world, entity, hierarchy->parent);
        }
    }
}
