/*=============================================================================

 File   : MeshRenderer.cpp
 Desc   : ECSのMeshRendererを描画キューへ提出する

------------------------------------------------------------------------------

 Date   : 2026/11/09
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

#if HESTIA_EDITOR
#include <algorithm>
#include "Editor/InspectorBuilder.h"
#endif

namespace Hestia
{
    namespace
    {
        // 生存中EntityのMeshRendererを返す。破棄予約済み・Component不在はnullptr
        MeshRenderer* ResolveMeshRenderer(EntityHandle entity) noexcept
        {
            // ECS の実体は破棄予約後も残るため、公開 API では予約済みの対象を除く
            if (!ECSSystem::IsLive(entity))
                return nullptr;

            return ECSSystem::GetComponent<MeshRenderer>(entity);
        }
    }

    AssetGuid MeshRenderer::GetMeshReference(EntityHandle entity)
    {
        const auto* renderer = ResolveMeshRenderer(entity);
        return renderer != nullptr && renderer->mesh != nullptr
            ? AssetSystem::GetReference(renderer->mesh->handle) : AssetGuid{};
    }

    bool MeshRenderer::SetMeshReference(EntityHandle entity, const AssetGuid& ref)
    {
        auto* renderer = ResolveMeshRenderer(entity);
        if (renderer == nullptr)
            return false;

        // 解決できなかった参照は、診断を出して未設定として復元する
        const auto* mesh = ref ? AssetSystem::Get(AssetSystem::Load<Mesh>(ref)) : nullptr;
        if (ref && !mesh)
            Logger::Error(std::format("Missing Mesh '{}' on Entity {}", AssetMetadata::FormatGuid(ref), entity.index));
        renderer->mesh = mesh;
        if (ECSSystem::HasComponent<StaticTag>(entity))
            StaticRenderSync::MarkDirty(entity);
        return true;
    }

    std::vector<AssetGuid> MeshRenderer::GetMaterialReferences(EntityHandle entity)
    {
        std::vector<AssetGuid> refs;
        const auto* renderer = ResolveMeshRenderer(entity);
        if (!renderer)
            return refs;

        refs.reserve(renderer->materials.size());
        for (const auto* material : renderer->materials)
            refs.push_back(material ? AssetSystem::GetReference(material->GetHandle()) : AssetGuid{});
        return refs;
    }

    bool MeshRenderer::SetMaterialReferences(EntityHandle entity, const std::vector<AssetGuid>& refs)
    {
        auto* renderer = ResolveMeshRenderer(entity);
        if (!renderer)
            return false;

        // スロットの順序を維持し、解決できなかった参照は未設定として復元する
        std::vector<const Material*> materials;
        materials.reserve(refs.size());
        for (std::size_t index = 0; index < refs.size(); ++index)
        {
            const auto& ref = refs[index];
            const auto* material = ref ? AssetSystem::Get(AssetSystem::Load<Material>(ref)) : nullptr;
            if (ref && !material)
                Logger::Error(std::format("Missing Material '{}' on Entity {}, slot {}",
                    AssetMetadata::FormatGuid(ref), entity.index, index));
            materials.push_back(material);
        }
        renderer->materials = std::move(materials);
        if (ECSSystem::HasComponent<StaticTag>(entity))
            StaticRenderSync::MarkDirty(entity);
        return true;
    }

#if HESTIA_EDITOR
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
#endif

    bool MeshRendererProcess::IsValid(EntityHandle entity) noexcept
    {
        return ResolveMeshRenderer(entity) != nullptr;
    }

    bool MeshRendererProcess::IsActive(EntityHandle entity) noexcept
    {
        const auto* renderer = ResolveMeshRenderer(entity);
        return renderer != nullptr && renderer->active;
    }

    bool MeshRendererProcess::SetActive(EntityHandle entity, bool active) noexcept
    {
        auto* renderer = ResolveMeshRenderer(entity);
        if (renderer == nullptr)
            return false;

        // Static は提出し直さないため、変更を通知して次の PreRender で再登録させる
        renderer->active = active;
        if (ECSSystem::HasComponent<StaticTag>(entity))
            StaticRenderSync::MarkDirty(entity);
        return true;
    }

    AssetHandle<Mesh> MeshRendererProcess::GetMesh(EntityHandle entity) noexcept
    {
        const auto* renderer = ResolveMeshRenderer(entity);
        return renderer != nullptr && renderer->mesh != nullptr ? renderer->mesh->handle : AssetHandle<Mesh>{};
    }

    bool MeshRendererProcess::SetMesh(EntityHandle entity, AssetHandle<Mesh> mesh)
    {
        auto* renderer = ResolveMeshRenderer(entity);
        if (renderer == nullptr)
            return false;

        // 空の Handle は解除。解決できない有効形式の Handle では現在の Mesh を保つ
        const auto* asset = mesh.IsValid() ? AssetSystem::Get(mesh) : nullptr;
        if (mesh.IsValid() && asset == nullptr)
            return false;

        renderer->mesh = asset;
        if (ECSSystem::HasComponent<StaticTag>(entity))
            StaticRenderSync::MarkDirty(entity);
        return true;
    }

    std::size_t MeshRendererProcess::GetMaterialCount(EntityHandle entity) noexcept
    {
        const auto* renderer = ResolveMeshRenderer(entity);
        return renderer != nullptr ? renderer->materials.size() : 0;
    }

    AssetHandle<Material> MeshRendererProcess::GetMaterial(EntityHandle entity, std::size_t index) noexcept
    {
        const auto* renderer = ResolveMeshRenderer(entity);
        if (renderer == nullptr || index >= renderer->materials.size())
            return AssetHandle<Material>{};

        const auto* material = renderer->materials[index];
        return material != nullptr ? material->GetHandle() : AssetHandle<Material>{};
    }

    bool MeshRendererProcess::SetMaterial(EntityHandle entity, std::size_t index, AssetHandle<Material> material)
    {
        auto* renderer = ResolveMeshRenderer(entity);
        if (renderer == nullptr)
            return false;

        // Asset の解決に失敗した場合は Slot の内容と数を保つ
        const auto* asset = material.IsValid() ? AssetSystem::Get(material) : nullptr;
        if (material.IsValid() && asset == nullptr)
            return false;

        auto& materials = renderer->materials;
        if (index >= materials.size())
        {
            // 既存 Slot の解除では配列を伸ばさず、設定時は間を未設定のまま残す
            if (asset == nullptr || index >= materials.max_size())
                return false;

            materials.resize(index + 1, nullptr);
        }

        materials[index] = asset;
        if (ECSSystem::HasComponent<StaticTag>(entity))
            StaticRenderSync::MarkDirty(entity);
        return true;
    }

    bool MeshRendererProcess::SetInstanceProperty(EntityHandle entity, MaterialPropertyID id, const MaterialPropertyValue& value)
    {
        auto* renderer = ResolveMeshRenderer(entity);
        if (!renderer || !renderer->instanceProperties.SetProperty(id, value))
            return false;

        if (ECSSystem::HasComponent<StaticTag>(entity))
            StaticRenderSync::MarkDirty(entity);
        return true;
    }

    bool MeshRendererProcess::RemoveInstanceProperty(EntityHandle entity, MaterialPropertyID id)
    {
        auto* renderer = ResolveMeshRenderer(entity);
        if (!renderer || !renderer->instanceProperties.Remove(id))
            return false;

        if (ECSSystem::HasComponent<StaticTag>(entity))
            StaticRenderSync::MarkDirty(entity);
        return true;
    }

    bool MeshRendererProcess::ClearInstanceProperties(EntityHandle entity)
    {
        auto* renderer = ResolveMeshRenderer(entity);
        if (!renderer)
            return false;

        // 上書きがあった場合だけ Static へ変更を通知する
        if (!renderer->instanceProperties.IsEmpty())
        {
            renderer->instanceProperties.Clear();
            if (ECSSystem::HasComponent<StaticTag>(entity))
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
            if (!entities[index].IsActive() || !renderer.active || !renderer.mesh)
                continue;

            // Chunkの移動後も記録できるよう、行列とSlot配列は描画キューへコピー
            GraphicsSystem::SubmitDynamic(caches[index].worldMatrix, renderer.mesh->handle,
                renderer.materials, renderer.instanceProperties.GetOverrides());
        }
    }
}
