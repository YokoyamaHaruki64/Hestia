/*=============================================================================

 File   : MeshRendererInspector.cpp
 Desc   : MeshRenderer の Inspector の定義と、Material の欄の並びを定義する。

------------------------------------------------------------------------------

 Date   : 2026/12/20
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "ECSProcess/Rendering/MeshRendererProcess.h"

#include "Asset/AssetData.h"
#include "Graphics/GraphicsSystem.h"
#include "ECS/ECSSystem.h"
#include "ECSProcess/Rendering/StaticRenderSync.h"
#include "ECSComponents/Transform/TransformData.h"
#include "Asset/AssetSystem.h"
#include "Log/Logger.h"
#include <format>
#include <algorithm>
#include "Editor/InspectorBuilder.h"

namespace Hestia
{
    std::vector<AssetGuid> MeshRendererProcess::GetInspectorMaterials(EntityHandle entity)
    {
        auto refs = MeshRenderer::GetMaterialReferences(entity);
        const auto* renderer = ECSSystem::GetComponent<MeshRenderer>(entity);
        if (renderer == nullptr || renderer->mesh == nullptr)
            return refs;

        // 保存値の並びを保ち、Mesh が参照する未割り当てスロットを末尾に補う
        const Mesh& mesh = *renderer->mesh;
        std::size_t slotCount = refs.size();
        for (std::size_t index = 0; index < mesh.GetSubMeshCount(); ++index)
        {
            SubMesh subMesh;
            if (mesh.GetSubMesh(index, subMesh))
                slotCount = std::max(slotCount, static_cast<std::size_t>(subMesh.materialSlot) + 1);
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
}
