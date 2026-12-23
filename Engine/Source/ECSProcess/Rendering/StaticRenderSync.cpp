/*=============================================================================

 File   : StaticRenderSync.cpp
 Desc   : 変更された Static の描画状態をフレーム単位で同期する。

------------------------------------------------------------------------------

 Date   : 2026/12/16
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "ECSProcess/Rendering/StaticRenderSync.h"

#include <utility>

#include "ECS/ECSSystem.h"
#include "Graphics/GraphicsSystem.h"
#include "ECSProcess/Rendering/MeshRendererProcess.h"
#include "ECSComponents/Transform/TransformData.h"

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
        // 1 フレーム分の変化を集め、1 つのコマンドで送る。全解除はレンダー側で必ず先に適用される
        StaticRenderableChanges changes;
        changes.clear = std::exchange(s_reset, false);

        for (const auto entity : s_dirty)
        {
            // Static は別に登録して描くので、Dynamic のときの行を返す
            const bool isStatic = ECSSystem::HasComponent<StaticTag>(entity);
            if (auto* dirty = isStatic ? ECSSystem::GetComponent<RenderDirty>(entity) : nullptr)
                *dirty = RenderDirty{};

            // 破棄済み・Dynamic 移行済み・非表示の対象は旧世代の登録だけを解除する
            const auto* renderer = ECSSystem::IsActive(entity) && isStatic
                ? ECSSystem::GetComponent<MeshRenderer>(entity) : nullptr;
            const auto* cache = renderer ? ECSSystem::GetComponent<TransformCache>(entity) : nullptr;
            const auto* bounds = renderer ? ECSSystem::GetComponent<WorldBounds>(entity) : nullptr;
            if (!cache || !bounds || !renderer->active || !renderer->mesh)
            {
                changes.removed.push_back(entity);
                continue;
            }

            // Chunk の借用を持ち越さず、参照先が固定の Asset と確定値だけを渡す
            // AABB は直前の ECS PreRender で WorldBoundsProcess が確定済み
            const auto overrides = renderer->instanceProperties.GetOverrides();
            changes.upserted.push_back({ entity, cache->worldMatrix, bounds->center, bounds->extents,
                renderer->mesh->handle, renderer->materials, { overrides.begin(), overrides.end() } });
        }
        s_dirty.clear();
        GraphicsSystem::SyncStaticRenderables(std::move(changes));
    }
}
