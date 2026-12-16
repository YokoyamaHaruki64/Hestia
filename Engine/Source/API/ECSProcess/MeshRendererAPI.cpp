/*=============================================================================

 File   : MeshRendererAPI.cpp
 Desc   : EntityHandle から MeshRenderer を解決し、描画設定を読み書きする。

------------------------------------------------------------------------------

 Date   : 2026/11/16
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "API/ECSProcess/MeshRendererAPI.h"

#include "Asset/AssetSystem.h"
#include "ECS/ECSSystem.h"
#include "Graphics/MeshRenderer.h"
#include "Graphics/StaticRenderSync.h"
#include "Log/Logger.h"

#include <format>

namespace Hestia
{
    namespace
    {
        MeshRenderer* ResolveMeshRenderer(EntityHandle entity) noexcept
        {
            // ECS の実体は破棄予約後も残るため、公開 API では予約済みの対象を除く
            const auto* owner = ECSSystem::GetEntity(entity);
            if (owner == nullptr || owner->IsDestroy())
                return nullptr;

            return ECSSystem::GetComponent<MeshRenderer>(entity);
        }
    }

    AssetGuid MeshRenderer::GetMeshReference(EntityHandle entity)
    {
        const auto* renderer = ResolveMeshRenderer(entity);
        return renderer != nullptr && renderer->m_mesh != nullptr
            ? AssetSystem::GetReference(renderer->m_mesh->m_handle) : AssetGuid{};
    }

    bool MeshRenderer::SetMeshReference(EntityHandle entity, const AssetGuid& ref)
    {
        auto* renderer = ResolveMeshRenderer(entity);
        if (renderer == nullptr)
            return false;

        // 解決できなかった参照は、診断を出して未設定として復元する
        const auto* mesh = ref ? AssetSystem::Get(AssetSystem::Load<Mesh>(ref)) : nullptr;
        if (ref && !mesh)
            Logger::Error(std::format("Missing Mesh '{}' on Entity {}", AssetMetadata::FormatGuid(ref), entity.m_index));
        renderer->m_mesh = mesh;
        if (ECSSystem::IsStatic(entity))
            StaticRenderSync::MarkDirty(entity);
        return true;
    }

    std::vector<AssetGuid> MeshRenderer::GetMaterialReferences(EntityHandle entity)
    {
        std::vector<AssetGuid> refs;
        const auto* renderer = ResolveMeshRenderer(entity);
        if (!renderer)
            return refs;

        refs.reserve(renderer->m_materials.size());
        for (const auto* material : renderer->m_materials)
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
                    AssetMetadata::FormatGuid(ref), entity.m_index, index));
            materials.push_back(material);
        }
        renderer->m_materials = std::move(materials);
        if (ECSSystem::IsStatic(entity))
            StaticRenderSync::MarkDirty(entity);
        return true;
    }

    MeshRendererAPI MeshRendererAPIImpl::CreateAPI() noexcept
    {
        return {
            .IsValid = [](EntityHandle entity) noexcept { return ResolveMeshRenderer(entity) != nullptr; },
            .IsActive = [](EntityHandle entity) noexcept
            {
                const auto* renderer = ResolveMeshRenderer(entity);
                return renderer != nullptr && renderer->m_active;
            },
            .SetActive = [](EntityHandle entity, bool active) noexcept
            {
                auto* renderer = ResolveMeshRenderer(entity);
                if (renderer == nullptr)
                    return false;

                renderer->m_active = active;
                if (ECSSystem::IsStatic(entity))
                    StaticRenderSync::MarkDirty(entity);
                return true;
            },
            .GetMesh = [](EntityHandle entity) noexcept
            {
                const auto* renderer = ResolveMeshRenderer(entity);
                if (renderer == nullptr || renderer->m_mesh == nullptr)
                    return AssetHandle<Mesh>{};

                return renderer->m_mesh->m_handle;
            },
            .SetMesh = [](EntityHandle entity, AssetHandle<Mesh> mesh)
            {
                auto* renderer = ResolveMeshRenderer(entity);
                if (renderer == nullptr)
                    return false;

                // 空の Handle は解除。解決できない有効形式の Handle では現在の Mesh を保つ
                const auto* asset = mesh.IsValid() ? AssetSystem::Get(mesh) : nullptr;
                if (mesh.IsValid() && asset == nullptr)
                    return false;

                renderer->m_mesh = asset;
                if (ECSSystem::IsStatic(entity))
                    StaticRenderSync::MarkDirty(entity);
                return true;
            },
            .GetMaterialCount = [](EntityHandle entity) noexcept -> std::size_t
            {
                const auto* renderer = ResolveMeshRenderer(entity);
                return renderer != nullptr ? renderer->m_materials.size() : 0;
            },
            .GetMaterial = [](EntityHandle entity, std::size_t index) noexcept
            {
                const auto* renderer = ResolveMeshRenderer(entity);
                if (renderer == nullptr || index >= renderer->m_materials.size())
                    return AssetHandle<Material>{};

                const auto* material = renderer->m_materials[index];
                return material != nullptr ? material->GetHandle() : AssetHandle<Material>{};
            },
            .SetMaterial = [](EntityHandle entity, std::size_t index, AssetHandle<Material> material)
            {
                auto* renderer = ResolveMeshRenderer(entity);
                if (renderer == nullptr)
                    return false;

                // Asset の解決に失敗した場合は Slot の内容と数を保つ
                const auto* asset = material.IsValid() ? AssetSystem::Get(material) : nullptr;
                if (material.IsValid() && asset == nullptr)
                    return false;

                auto& materials = renderer->m_materials;
                if (index >= materials.size())
                {
                    // 既存 Slot の解除では配列を伸ばさず、設定時は間を未設定のまま残す
                    if (asset == nullptr || index >= materials.max_size())
                        return false;

                    materials.resize(index + 1, nullptr);
                }

                materials[index] = asset;
                if (ECSSystem::IsStatic(entity))
                    StaticRenderSync::MarkDirty(entity);
                return true;
            },
            .GetInstanceColor = [](EntityHandle entity) noexcept
            {
                const auto* renderer = ResolveMeshRenderer(entity);
                return renderer != nullptr ? renderer->m_instanceColor : Vector4{ 1.0f, 1.0f, 1.0f, 1.0f };
            },
            .SetInstanceColor = [](EntityHandle entity, const Vector4& color) noexcept
            {
                auto* renderer = ResolveMeshRenderer(entity);
                if (renderer == nullptr)
                    return false;

                renderer->m_instanceColor = color;
                if (ECSSystem::IsStatic(entity))
                    StaticRenderSync::MarkDirty(entity);
                return true;
            },
        };
    }
}
