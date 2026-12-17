/*=============================================================================

 File   : UIProcess.cpp
 Desc   : スクリーンスペースUIの更新と描画提出を行う

------------------------------------------------------------------------------

 Date   : 2026/12/07
 Author : Yokoyama Haruki

===============================================================================*/

#include "pch.h"
#include "UI/UIProcess.h"

#include <algorithm>
#include <cmath>

#include "Asset/AssetSystem.h"
#include "ECS/ECSSystem.h"
#include "Graphics/GraphicsSystem.h"
#include "Transform/EntityHierarchy.h"
#include "Transform/TransformData.h"
#include "UI/UIData.h"

#if HESTIA_EDITOR
#include <array>
#include "Editor/InspectorBuilder.h"
#include "Editor/InspectorUI.h"
#endif

namespace Hestia
{
    namespace
    {
        template<class T>
        T* GetLiveComponent(EntityHandle entity)
        {
            const auto* row = ECSSystem::GetEntity(entity);
            return row != nullptr && !row->IsDestroy() ? ECSSystem::GetComponent<T>(entity) : nullptr;
        }

        Vector2 ToVector2(UIAlignment alignment)
        {
            const auto index = static_cast<int>(alignment);
            return { (index % 3) * 0.5f, (index / 3) * 0.5f };
        }

#if HESTIA_EDITOR
        InspectorEditState DrawAlignmentGrid(const char* name, std::int32_t& value, void*, InspectorItemFlags flags)
        {
            static constexpr std::array labels{ "TL", "TC", "TR", "ML", "MC", "MR", "BL", "BC", "BR" };
            constexpr std::int32_t columns = 3;

            // 候補を UIAlignment と同じ行優先順に並べ、現在値をボタン色で強調する
            const auto row = InspectorUI::BeginPropertyRow(name);
            const float height = ImGui::GetFrameHeight();
            const float spacing = ImGui::GetStyle().ItemSpacing.x;
            const float available = row.m_valueWidth - spacing * (columns - 1);
            const float width = std::clamp(available / columns, 1.0f, height * 2.0f);
            bool changed = false;
            ImGui::BeginDisabled(InspectorDetail::IsReadOnly(flags) || !row.m_editable);
            for (std::int32_t index = 0; index < static_cast<std::int32_t>(labels.size()); ++index)
            {
                const int rowIndex = index / columns;
                const int column = index % columns;
                ImGui::SetCursorScreenPos({ row.m_valuePosition.x + static_cast<float>(column) * (width + spacing),
                    row.m_valuePosition.y + static_cast<float>(rowIndex) * (height + spacing) });

                const bool selected = index == value;
                if (selected)
                    ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
                if (ImGui::Button(labels[index], { width, height }) && !selected)
                {
                    value = index;
                    changed = true;
                }
                if (selected)
                    ImGui::PopStyleColor();
            }
            ImGui::EndDisabled();
            InspectorUI::EndPropertyRow();
            return { changed, false };
        }
#endif
    }

    Vector2 Canvas::GetReferenceSize(EntityHandle entity)
    {
        const auto* canvas = GetLiveComponent<const Canvas>(entity);
        return canvas != nullptr ? canvas->m_referenceSize : Vector2{};
    }

    bool Canvas::SetReferenceSize(EntityHandle entity, const Vector2& size)
    {
        auto* canvas = GetLiveComponent<Canvas>(entity);
        if (canvas == nullptr || !std::isfinite(size.x) || !std::isfinite(size.y) || size.x <= 0.0f || size.y <= 0.0f)
            return false;

        // 次のPreRenderで現在の描画先に合わせて倍率と投影を再計算する
        canvas->m_referenceSize = size;
        return true;
    }

    UITransform* UITransform::Resolve(EntityHandle entity)
    {
        return GetLiveComponent<UITransform>(entity);
    }

    void UITransform::Invalidate(EntityHandle entity)
    {
        UITransformProcess::MarkDirty(entity);
    }

    AssetGuid UIImage::GetMainImage(EntityHandle entity)
    {
        const auto* image = GetLiveComponent<const UIImage>(entity);
        return image != nullptr ? AssetSystem::GetReference(image->m_mainImage) : AssetGuid{};
    }

    bool UIImage::SetMainImage(EntityHandle entity, const AssetGuid& ref)
    {
        auto* image = GetLiveComponent<UIImage>(entity);
        if (image == nullptr)
            return false;

        // 保存済み参照は既存Assetの解決経路に渡す
        image->m_mainImage = ref ? AssetSystem::Load<Texture>(ref) : AssetHandle<Texture>{};
        if (ref && !image->m_mainImage.IsValid())
            Logger::Warning("Could not load UIImage MainImage");
        return true;
    }

    AssetGuid UIImage::GetMaterial(EntityHandle entity)
    {
        const auto* image = GetLiveComponent<const UIImage>(entity);
        return image != nullptr ? AssetSystem::GetReference(image->m_material) : AssetGuid{};
    }

    bool UIImage::SetMaterial(EntityHandle entity, const AssetGuid& ref)
    {
        auto* image = GetLiveComponent<UIImage>(entity);
        if (image == nullptr)
            return false;

        // 未設定のMaterialは描画パスの標準Materialを使う
        image->m_material = ref ? AssetSystem::Load<Material>(ref) : AssetHandle<Material>{};
        if (ref && !image->m_material.IsValid())
            Logger::Warning("Could not load UIImage Material");
        return true;
    }

#if HESTIA_EDITOR
    InspectorLayout CanvasProcess::BuildInspector(InspectorBuilder builder)
    {
        builder.Property<&Canvas::m_referenceSize>("Reference Size").Setter(&Canvas::SetReferenceSize);
        return builder.Build();
    }

    InspectorLayout UITransformProcess::BuildInspector(InspectorBuilder builder)
    {
        // 配置項目は既存の Setter を使い、編集や履歴適用のたびに子孫の配置を無効化する
        builder
            .Property<std::int32_t>("Anchor")
                .Getter(&UITransform::GetAlignment<&UITransform::m_anchor>)
                .Setter(&UITransform::SetAlignment<&UITransform::m_anchor>)
                .Custom(&DrawAlignmentGrid)
            .Property<std::int32_t>("Pivot")
                .Getter(&UITransform::GetAlignment<&UITransform::m_pivot>)
            .Setter(&UITransform::SetAlignment<&UITransform::m_pivot>)
                .Custom(&DrawAlignmentGrid)
            .Property<&UITransform::m_position>("Position")
                .Setter(&UITransform::SetValue<Vector2, &UITransform::m_position>)
            .Property<&UITransform::m_size>("Size")
                .Setter(&UITransform::SetValue<Vector2, &UITransform::m_size>)
            .Property<&UITransform::m_rotation>("Rotation (rad)")
                .Setter(&UITransform::SetValue<float, &UITransform::m_rotation>)
            .Property<&UITransform::m_scale>("Scale")
                .Setter(&UITransform::SetValue<Vector2, &UITransform::m_scale>);
        return builder.Build();
    }

    InspectorLayout UIImageProcess::BuildInspector(InspectorBuilder builder)
    {
        builder
            .Property<AssetGuid>("Main Image")
                .Getter(&UIImage::GetMainImage)
                .Setter(&UIImage::SetMainImage)
                .DropAsset(AssetType::Texture)
            .Property<AssetGuid>("Material")
                .Getter(&UIImage::GetMaterial)
                .Setter(&UIImage::SetMaterial)
                .DropAsset(AssetType::Material)
            .Property<&UIImage::m_color>("Color").ColorRGBA()
            .Property<&UIImage::m_priority>("Priority");
        return builder.Build();
    }
#endif

    void CanvasProcess::Run(std::size_t count, const Entity* entities, Write<Canvas> canvases)
    {
        // 非表示または未初期化の描画先では投影の更新を見送る
        const auto screen = GraphicsSystem::GetScreenSize();
        if (screen.x <= 0.0f || screen.y <= 0.0f)
            return;

        for (std::size_t index = 0; index < count; ++index)
        {
            if (entities[index].IsDestroy())
                continue;

            auto& canvas = canvases[index];
            const float scale = (std::min)(screen.x / canvas.m_referenceSize.x, screen.y / canvas.m_referenceSize.y);
            const Vector2 logical = screen / scale;
            if (!std::isfinite(logical.x) || !std::isfinite(logical.y) || logical.x <= 0.0f || logical.y <= 0.0f)
                continue;
            canvas.m_canvasScale = scale;

            // 解像度倍率だけが変わる場合は、論理座標上の配置を再利用する
            if (logical.x == canvas.m_canvasSize.x && logical.y == canvas.m_canvasSize.y)
                continue;
            canvas.m_canvasSize = logical;
            canvas.m_projection = Matrix4x4_SIMD{
                2.0f / logical.x, 0.0f, 0.0f, 0.0f,
                0.0f, -2.0f / logical.y, 0.0f, 0.0f,
                0.0f, 0.0f, 1.0f, 0.0f,
                -1.0f, 1.0f, 0.0f, 1.0f };
            UITransformProcess::MarkDirty(entities[index].GetHandle());
        }
    }

    bool UITransformProcess::SetParent(EntityHandle entity, EntityHandle parent)
    {
        auto* system = ECSSystem::s_instance;
        if (system == nullptr || !system->m_isInitialized || GetLiveComponent<UITransform>(entity) == nullptr)
            return false;

        // CanvasはUIのルート。通常のUIはUI親に接続するかルートへ移す
        if (parent != EntityHandle{} && (GetLiveComponent<const Canvas>(entity) != nullptr ||
            GetLiveComponent<const UITransform>(parent) == nullptr))
            return false;

        auto& world = system->m_world;
        if (!EntityHierarchy::SetParent(world, entity, parent))
            return false;

        // 設定値を保持し、移動先の矩形を使って次のPreRenderで再配置する
        MarkDirty(entity);
        return true;
    }

    void UITransformProcess::MarkDirty(EntityHandle entity)
    {
        auto* transform = GetLiveComponent<UITransform>(entity);
        if (transform == nullptr || transform->m_dirty)
            return;

        // 既にDirtyな枝は伝播済み。座標系の異なる子ではUIの伝播を止める
        transform->m_dirty = true;
        for (const auto child : EntityHierarchy::GetChildren(entity))
            MarkDirty(child);
    }

    void UITransformProcess::UpdateWorld(EntityHandle entity, UITransform& transform, TransformCache& cache)
    {
        if (!transform.m_dirty)
            return;

        // Canvasは配置設定から独立した、論理座標系の原点
        transform.m_dirty = false;
        transform.m_canvas = {};
        const auto parent = EntityHierarchy::GetParent(entity);
        if (GetLiveComponent<const Canvas>(entity) != nullptr)
        {
            cache.m_worldMatrix = Matrix4x4_SIMD::Identity();
            if (!parent.IsValid())
                transform.m_canvas = entity;
            return;
        }

        // Chunkの走査順にかかわらず親の行列とCanvas参照を先に確定する
        auto* parentTransform = GetLiveComponent<UITransform>(parent);
        auto* parentCache = GetLiveComponent<TransformCache>(parent);
        if (parentTransform == nullptr || parentCache == nullptr)
            return;

        UpdateWorld(parent, *parentTransform, *parentCache);
        if (!parentTransform->m_canvas.IsValid())
            return;

        const auto* parentCanvas = GetLiveComponent<const Canvas>(parent);
        const Vector2 parentSize = parentCanvas != nullptr ? parentCanvas->m_canvasSize : parentTransform->m_size;
        const Vector2 pivot = transform.m_size * ToVector2(transform.m_pivot);
        const Vector2 anchor = parentSize * ToVector2(transform.m_anchor) + transform.m_position;

        // Pivotを原点へ移してから拡縮と回転を適用し、親のCanvas内行列へ合成する
        auto worldMatrix = Matrix4x4_SIMD::Translation(-pivot.x, -pivot.y, 0.0f);
        worldMatrix *= Matrix4x4_SIMD::Scaling(transform.m_scale.x, transform.m_scale.y, 1.0f);
        worldMatrix *= Matrix4x4_SIMD::RotationZ(transform.m_rotation);
        worldMatrix *= Matrix4x4_SIMD::Translation(anchor.x, anchor.y, 0.0f);
        worldMatrix *= parentCache->m_worldMatrix;
        cache.m_worldMatrix = worldMatrix;
        transform.m_canvas = parentTransform->m_canvas;
    }

    void UITransformProcess::Run(std::size_t count, const Entity* entities, Write<UITransform> transforms,
        Write<TransformCache> caches)
    {
        for (std::size_t index = 0; index < count; ++index)
        {
            if (!entities[index].IsDestroy() && transforms[index].m_dirty)
                UpdateWorld(entities[index].GetHandle(), transforms[index], caches[index]);
        }
    }

    void UIImageProcess::Run(std::size_t count, const Entity* entities,
        Read<UITransform> transforms, Read<TransformCache> caches, Read<UIImage> images)
    {
        if (count == 0)
            return;

        const auto* quad = AssetSystem::Get(AssetSystem::Load<Mesh>("quad"));
        if (!quad)
            return;
        AssetHandle<Material> defaultMaterialHandle;

        for (std::size_t index = 0; index < count; ++index)
        {
            const auto& transform = transforms[index];
            const auto& image = images[index];
            if (!entities[index].IsActive() || !transform.m_canvas.IsValid())
                continue;

            const auto* canvasEntity = ECSSystem::GetEntity(transform.m_canvas);
            const auto* canvas = ECSSystem::GetComponent<const Canvas>(transform.m_canvas);
            if (canvasEntity == nullptr || !canvasEntity->IsActive() || canvas == nullptr || canvas->m_canvasScale <= 0.0f)
                continue;

            // 共用 Quad Mesh の中心原点と Y 向きを UITransform の左上原点へ合わせる
            const Vector2 size = entities[index].GetHandle() == transform.m_canvas ? canvas->m_canvasSize : transform.m_size;
            auto drawWorld = Matrix4x4_SIMD::Translation(0.5f, -0.5f, 0.0f);
            drawWorld *= Matrix4x4_SIMD::Scaling(size.x, -size.y, 1.0f);
            drawWorld *= caches[index].m_worldMatrix;
            if (!image.m_material.IsValid() && !defaultMaterialHandle.IsValid())
                defaultMaterialHandle = AssetSystem::Load<Material>("Materials/UI/UIStandard.material");
            const auto* material = AssetSystem::Get(
                image.m_material.IsValid() ? image.m_material : defaultMaterialHandle);
            if (!material || !material->GetShader())
                continue;

            // Canvas の投影と描画順を UI 専用の提出列に保持する
            GraphicsSystem::SubmitUI({
                .m_worldMatrix = drawWorld,
                .m_projection = canvas->m_projection,
                .m_color = image.m_color,
                .m_mesh = quad->m_handle,
                .m_material = material,
                .m_mainImage = image.m_mainImage,
                .m_priority = image.m_priority,
            });
        }
    }
}
