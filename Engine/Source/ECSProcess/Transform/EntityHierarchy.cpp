/*=============================================================================

 File   : EntityHierarchy.cpp
 Desc   : TransformHierarchyの親子関係を操作・走査する

------------------------------------------------------------------------------

 Date   : 2026/12/07
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "ECSProcess/Transform/EntityHierarchy.h"

#include <algorithm>
#include <array>

#include "ECS/Component.h"
#include "ECS/ECSSystem.h"
#include "ECSProcess/Transform/TransformProcess.h"

namespace Hestia
{
    namespace
    {
        // 生存中で破棄予約されていないEntityのTransformHierarchyを返す
        TransformHierarchy* FindLiveHierarchy(EntityHandle entity)
        {
            return ECSSystem::IsLive(entity) ? ECSSystem::GetComponent<TransformHierarchy>(entity) : nullptr;
        }
    }

    EntityHandle EntityHierarchy::GetParent(EntityHandle entity)
    {
        const auto* hierarchy = FindLiveHierarchy(entity);
        return hierarchy != nullptr ? hierarchy->parent : EntityHandle{};
    }

    std::span<const EntityHandle> EntityHierarchy::GetChildren(EntityHandle entity)
    {
        const auto* hierarchy = FindLiveHierarchy(entity);
        return hierarchy != nullptr ? std::span<const EntityHandle>(hierarchy->children) :
            std::span<const EntityHandle>{};
    }

    std::vector<EntityHandle> EntityHierarchy::GetAllHierarchy(EntityHandle root)
    {
        return GetAllHierarchy(std::span{ &root, 1 });
    }

    std::vector<EntityHandle> EntityHierarchy::GetAllHierarchy(std::span<const EntityHandle> roots)
    {
        // PrefabのUndo/Redoで旧Handleと対応付けられるよう、登録順で幅優先に辿る
        std::vector<EntityHandle> entities;
        const auto appendLive = [&](EntityHandle handle)
        {
            if (FindLiveHierarchy(handle) != nullptr)
                entities.push_back(handle);
        };
        for (const auto root : roots)
            appendLive(root);

        // 結果配列をqueueとして使い、追加された子を順に展開する
        for (std::size_t index = 0; index < entities.size(); ++index)
        {
            const auto* hierarchy = ECSSystem::GetComponent<const TransformHierarchy>(entities[index]);
            for (const auto child : hierarchy->children)
                appendLive(child);
        }
        return entities;
    }

    void EntityHierarchy::CollectRoots(std::vector<EntityHandle>& roots,
        std::vector<EntityHandle>* entities)
    {
        const auto* registry = ECSSystem::GetRegistry();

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

    bool EntityHierarchy::PrepareParentChange(EntityHandle entity, EntityHandle parent)
    {
        // 自身と親の実体・共通Componentを確かめる
        auto* childHierarchy = FindLiveHierarchy(entity);
        if (childHierarchy == nullptr || (!parent.IsValid() && parent != EntityHandle{}))
            return false;

        TransformHierarchy* parentHierarchy = nullptr;
        if (parent.IsValid())
        {
            parentHierarchy = FindLiveHierarchy(parent);
            if (parentHierarchy == nullptr || parent == entity)
                return false;
        }

        // 親が変わらない場合は確定処理も不要
        if (childHierarchy->parent == parent)
            return true;

        // 新しい親の祖先に自身があれば循環する
        for (auto ancestor = parent; ancestor.IsValid(); ancestor = GetParent(ancestor))
        {
            if (ancestor == entity)
                return false;
        }

        // 親変更の確定時にメモリ確保が起きないよう子一覧の容量を先に確保する
        if (parentHierarchy != nullptr)
            parentHierarchy->children.reserve(parentHierarchy->children.size() + 1);
        return true;
    }

    bool EntityHierarchy::SetParent(EntityHandle entity, EntityHandle parent)
    {
        return PrepareParentChange(entity, parent) && CommitParentChange(entity, parent);
    }

    bool EntityHierarchy::CommitParentChange(EntityHandle entity, EntityHandle parent)
    {
        // Dynamicな親に接続する前に、移動する部分木のStaticTagを解除する
        if (parent.IsValid() && ECSSystem::HasComponent<StaticTag>(entity) &&
            !ECSSystem::HasComponent<StaticTag>(parent) && !TransformProcess::SetStatic(entity, false))
            return false;

        // StaticTag解除で列が移動し得るため、LinkParentはHandleから引き直す
        LinkParent(entity, parent);
        return true;
    }

    void EntityHierarchy::LinkParent(EntityHandle entity, EntityHandle parent)
    {
        auto& hierarchy = *ECSSystem::GetComponent<TransformHierarchy>(entity);
        if (hierarchy.parent == parent)
            return;

        // 旧親から外して新親へ加え、最後に子の親Handleを確定する
        if (hierarchy.parent.IsValid())
            UnlinkFromParent(entity, hierarchy.parent);
        if (parent.IsValid())
            ECSSystem::GetComponent<TransformHierarchy>(parent)->children.push_back(entity);
        hierarchy.parent = parent;
    }

    void EntityHierarchy::UnlinkFromParent(EntityHandle entity, EntityHandle parent)
    {
        auto* hierarchy = ECSSystem::GetComponent<TransformHierarchy>(parent);
        if (hierarchy != nullptr)
            std::erase(hierarchy->children, entity);
    }

    void EntityHierarchy::UnlinkDestroyed(std::span<const EntityHandle> entities)
    {
        // 破棄予定の親子も参照できる間に、Handleを親の子一覧から外す
        for (const auto entity : entities)
        {
            const auto* hierarchy = ECSSystem::GetComponent<const TransformHierarchy>(entity);
            if (hierarchy != nullptr && hierarchy->parent.IsValid())
                UnlinkFromParent(entity, hierarchy->parent);
        }
    }
}
