/*=============================================================================

 File   : MeshRenderer.cpp
 Desc   : ECSのMeshRendererを描画キューへ提出する

------------------------------------------------------------------------------

 Date   : 2026/11/09
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Graphics/MeshRenderer.h"

#include "Asset/AssetData.h"
#include "Graphics/GraphicsSystem.h"
#include "ECS/ECSSystem.h"
#include "Graphics/StaticRenderSync.h"
#include "Transform/TransformData.h"

#if HESTIA_EDITOR
#include <algorithm>
#include "Editor/InspectorBuilder.h"
#endif

namespace Hestia
{
#if HESTIA_EDITOR
    std::vector<AssetGuid> MeshRendererProcess::GetInspectorMaterials(EntityHandle entity)
    {
        auto refs = MeshRenderer::GetMaterialReferences(entity);
        const auto* renderer = ECSSystem::GetComponent<MeshRenderer>(entity);
        if (renderer == nullptr || renderer->m_mesh == nullptr)
            return refs;

        // 保存値の並びを保ち、Mesh が参照する未割り当てスロットを末尾に補う
        const Mesh& mesh = *renderer->m_mesh;
        std::size_t slotCount = refs.size();
        for (std::size_t index = 0; index < mesh.GetSubMeshCount(); ++index)
        {
            SubMesh subMesh;
            if (mesh.GetSubMesh(index, subMesh))
                slotCount = std::max(slotCount, static_cast<std::size_t>(subMesh.m_materialSlot) + 1);
        }
        refs.resize(slotCount);
        return refs;
    }

    InspectorLayout MeshRendererProcess::BuildInspector(InspectorBuilder builder)
    {
        // Material の配列も、各要素は単体と同じ GUID のドロップ欄で編集する
        builder
            .Property<AssetGuid>("Mesh")
                .Getter(&MeshRenderer::GetMeshReference)
                .Setter(&MeshRenderer::SetMeshReference)
                .DropAsset(AssetType::Mesh)
            .Property<std::vector<AssetGuid>>("Materials")
                .Getter(&GetInspectorMaterials)
                .Setter(&MeshRenderer::SetMaterialReferences)
                .DropAsset(AssetType::Material);
        return builder.Build();
    }
#endif

    bool MeshRenderer::SetInstanceProperty(EntityHandle entity, MaterialPropertyID id, const MaterialPropertyValue& value)
    {
        const auto* owner = ECSSystem::GetEntity(entity);
        auto* renderer = owner && !owner->IsDestroy() ? ECSSystem::GetComponent<MeshRenderer>(entity) : nullptr;
        if (!renderer || !renderer->m_instanceProperties.SetProperty(id, value))
            return false;

        if (ECSSystem::IsStatic(entity))
            StaticRenderSync::MarkDirty(entity);
        return true;
    }

    bool MeshRenderer::RemoveInstanceProperty(EntityHandle entity, MaterialPropertyID id)
    {
        const auto* owner = ECSSystem::GetEntity(entity);
        auto* renderer = owner && !owner->IsDestroy() ? ECSSystem::GetComponent<MeshRenderer>(entity) : nullptr;
        if (!renderer || !renderer->m_instanceProperties.Remove(id))
            return false;

        if (ECSSystem::IsStatic(entity))
            StaticRenderSync::MarkDirty(entity);
        return true;
    }

    bool MeshRenderer::ClearInstanceProperties(EntityHandle entity)
    {
        const auto* owner = ECSSystem::GetEntity(entity);
        auto* renderer = owner && !owner->IsDestroy() ? ECSSystem::GetComponent<MeshRenderer>(entity) : nullptr;
        if (!renderer)
            return false;

        if (!renderer->m_instanceProperties.IsEmpty())
        {
            renderer->m_instanceProperties.Clear();
            if (ECSSystem::IsStatic(entity))
                StaticRenderSync::MarkDirty(entity);
        }
        return true;
    }

    void MeshRendererProcess::Run(std::size_t count, const Entity* entities,
        Read<TransformCache> caches, Read<MeshRenderer> renderers, Without<StaticTag>)
    {
        for (std::size_t index = 0; index < count; ++index)
        {
            // 描画可能なMeshだけを提出する。Materialの代替は描画パスが決める
            const MeshRenderer& renderer = renderers[index];
            if (!entities[index].IsActive() || !renderer.m_active || !renderer.m_mesh)
                continue;

            // Chunkの移動後も記録できるよう、行列とSlot配列は描画キューへコピー
            GraphicsSystem::SubmitDynamic(caches[index].m_worldMatrix, renderer.m_mesh->m_handle,
                renderer.m_materials, renderer.m_instanceProperties.GetOverrides());
        }
    }
}
