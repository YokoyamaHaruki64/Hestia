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

        // 描画に使う値の変更を伝える。Static は StaticRenderSync、Dynamic は次の PreRender が拾う
        void MarkChanged(EntityHandle entity)
        {
            if (ECSSystem::HasComponent<StaticTag>(entity))
                StaticRenderSync::MarkDirty(entity);
            else if (auto* dirty = ECSSystem::GetComponent<RenderDirty>(entity))
                dirty->MarkAll();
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
        MarkChanged(entity);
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
        MarkChanged(entity);
        return true;
    }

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
        MarkChanged(entity);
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
        MarkChanged(entity);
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
        MarkChanged(entity);
        return true;
    }

    bool MeshRendererProcess::SetInstanceProperty(EntityHandle entity, MaterialPropertyID id, const MaterialPropertyValue& value)
    {
        auto* renderer = ResolveMeshRenderer(entity);
        if (!renderer || !renderer->instanceProperties.SetProperty(id, value))
            return false;

        MarkChanged(entity);
        return true;
    }

    bool MeshRendererProcess::RemoveInstanceProperty(EntityHandle entity, MaterialPropertyID id)
    {
        auto* renderer = ResolveMeshRenderer(entity);
        if (!renderer || !renderer->instanceProperties.Remove(id))
            return false;

        MarkChanged(entity);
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
            MarkChanged(entity);
        }
        return true;
    }

    static_assert(RenderDirty::WRITE_COUNT == DX12_FRAME_COUNT);

    RenderObjects* MeshRendererProcess::s_objects = nullptr;

    void MeshRendererProcess::BeginJobs(std::uint32_t)
    {
        s_objects = GraphicsSystem::BeginRenderObjects(ECSSystem::CountEntities<MeshRenderer>());
    }

    void MeshRendererProcess::Run(std::size_t count, const Entity* entities,
        Read<TransformCache> caches, Read<MeshRenderer> renderers, Read<WorldBounds> bounds,
        Write<RenderDirty> dirties, Without<StaticTag>)
    {
        // Graphicsなしで ECS を動かす場合は書き込み先がない
        if (!s_objects)
            return;

        auto& objects = *s_objects;
        for (std::size_t index = 0; index < count; ++index)
        {
            // 表示の切り替えと破棄の予約は、前に見た状態との違いで気づく
            auto& dirty = dirties[index];
            const bool active = entities[index].IsActive();
            if (dirty.wasActive != active)
            {
                dirty.wasActive = active;
                dirty.MarkAll();
            }

            // 変わっていない物体は、ほかの列を読まずに飛ばす
            if (dirty.transformDirty == 0)
                continue;
            --dirty.transformDirty;

            // 描かない物体は行を空にする。残りの値は、再び描けるようになって残り回数が戻ってから書く
            const MeshRenderer& renderer = renderers[index];
            auto& renderId = dirty.renderId;
            if (!active || !renderer.active || !renderer.mesh)
            {
                if (renderId.IsValid())
                    objects.bounds.SetEmpty(renderId.Get());
                continue;
            }
            if (!renderId.IsValid())
                renderId.Acquire();

            // AABB は同じ PreRender で先に走る WorldBoundsProcess が確定済み
            const auto row = renderId.Get();
            objects.bounds.Set(row, bounds[index].center, bounds[index].extents);
            objects.matrices[row] = caches[index].worldMatrix;
            if (dirty.assetDirty == 0)
                continue;
            --dirty.assetDirty;

            // Asset は Handle で渡し、GPU の実体は描画側が index で引く
            objects.meshes[row] = renderer.mesh->handle;
            auto& materials = objects.materials[row];
            const auto slots = materials.Resize(renderer.materials.size());
            for (std::size_t slot = 0; slot < slots.size(); ++slot)
            {
                const auto* material = renderer.materials[slot];
                slots[slot] = material ? material->GetHandle() : AssetHandle<Material>{};
            }

            // 上書き値を持つ物体だけが書き、持たない物体は印だけを消す
            materials.hasProperties = !renderer.instanceProperties.IsEmpty();
            if (materials.hasProperties)
            {
                const auto overrides = renderer.instanceProperties.GetOverrides();
                objects.properties[row].assign(overrides.begin(), overrides.end());
            }
        }
    }
}
