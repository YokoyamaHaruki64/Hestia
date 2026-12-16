/*=============================================================================

 File   : StaticRenderSync.cpp
 Desc   : 変更された Static の描画状態をフレーム単位で同期する。

------------------------------------------------------------------------------

 Date   : 2026/12/16
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Graphics/StaticRenderSync.h"

#include "ECS/ECSSystem.h"
#include "Graphics/GraphicsSystem.h"
#include "Graphics/MeshRenderer.h"
#include "Transform/TransformData.h"

namespace Hestia
{
    void StaticRenderSync::MarkDirty(EntityHandle entity)
    {
        s_dirty.insert(entity);
    }

    void StaticRenderSync::MarkWorldReset()
    {
        s_dirty.clear();
        s_reset = true;
    }

    void StaticRenderSync::PreRender()
    {
        // 同じフレームで新 Scene の登録が続くため、全解除を必ず先に積む
        if (s_reset)
        {
            GraphicsSystem::EnqueueClearStatic();
            s_reset = false;
        }

        for (const auto entity : s_dirty)
        {
            // 破棄済み・Dynamic 移行済み・非表示の対象は旧世代の登録だけを解除する
            const auto* owner = ECSSystem::GetEntity(entity);
            const auto* renderer = owner && owner->IsActive() && ECSSystem::IsStatic(entity)
                ? ECSSystem::GetComponent<MeshRenderer>(entity) : nullptr;
            const auto* cache = renderer ? ECSSystem::GetComponent<TransformCache>(entity) : nullptr;
            if (!cache || !renderer->m_active || !renderer->m_mesh)
            {
                GraphicsSystem::EnqueueRemoveStatic(entity);
                continue;
            }

            // Chunk の借用を持ち越さず、参照先が固定の Asset と確定値だけを渡す
            const auto overrides = renderer->m_instanceProperties.GetOverrides();
            GraphicsSystem::EnqueueUpsertStatic({ entity, cache->m_worldMatrix,
                renderer->m_mesh->m_handle, renderer->m_materials, { overrides.begin(), overrides.end() } });
        }
        s_dirty.clear();
    }
}
