/*=============================================================================

 File   : UIInspector.cpp
 Desc   : Canvas・UITransform・UIImage の Inspector の定義と、配置の基準点の欄を定義する。

------------------------------------------------------------------------------

 Date   : 2026/12/20
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "ECSProcess/UI/UIProcess.h"

#include <algorithm>
#include <cmath>
#include "Asset/AssetSystem.h"
#include "ECS/ECSSystem.h"
#include "Graphics/GraphicsSystem.h"
#include "ECSProcess/Transform/EntityHierarchy.h"
#include "ECSComponents/Transform/TransformData.h"
#include "ECSComponents/UI/UIData.h"
#include <array>
#include "Editor/InspectorBuilder.h"
#include "Editor/InspectorUI.h"

namespace Hestia
{
    namespace
    {
        InspectorEditState DrawAlignmentGrid(EntityHandle, const char* name, std::int32_t& value, InspectorItemFlags flags)
        {
            static constexpr std::array labels{ "TL", "TC", "TR", "ML", "MC", "MR", "BL", "BC", "BR" };
            constexpr std::int32_t columns = 3;

            // 候補を UIAlignment と同じ行優先順に並べ、現在値をボタン色で強調する
            const auto row = InspectorUI::BeginPropertyRow(name);
            const float height = ImGui::GetFrameHeight();
            const float spacing = ImGui::GetStyle().ItemSpacing.x;
            const float available = row.valueWidth - spacing * (columns - 1);
            const float width = std::clamp(available / columns, 1.0f, height * 2.0f);
            bool changed = false;
            ImGui::BeginDisabled(IsReadOnly(flags) || !row.editable);
            for (std::int32_t index = 0; index < static_cast<std::int32_t>(labels.size()); ++index)
            {
                const int rowIndex = index / columns;
                const int column = index % columns;
                ImGui::SetCursorScreenPos({ row.valuePosition.x + static_cast<float>(column) * (width + spacing),
                    row.valuePosition.y + static_cast<float>(rowIndex) * (height + spacing) });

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
    }

    InspectorLayout CanvasProcess::BuildInspector(InspectorBuilder builder)
    {
        builder.Property<&Canvas::referenceSize>("Reference Size").Setter(&Canvas::SetReferenceSize);
        return builder.Build();
    }

    InspectorLayout UITransformProcess::BuildInspector(InspectorBuilder builder)
    {
        // 配置項目は既存の Setter を使い、編集や履歴適用のたびに子孫の配置を無効化する
        builder
            .Property<std::int32_t>("Anchor")
                .Getter(&UITransform::GetAlignment<&UITransform::anchor>)
                .Setter(&UITransform::SetAlignment<&UITransform::anchor>)
                .Custom(&DrawAlignmentGrid)
            .Property<std::int32_t>("Pivot")
                .Getter(&UITransform::GetAlignment<&UITransform::pivot>)
                .Setter(&UITransform::SetAlignment<&UITransform::pivot>)
                .Custom(&DrawAlignmentGrid)
            .Property<&UITransform::position>("Position")
                .Setter(&UITransform::SetValue<Vector2, &UITransform::position>)
            .Property<&UITransform::size>("Size")
                .Setter(&UITransform::SetValue<Vector2, &UITransform::size>)
            .Property<&UITransform::rotation>("Rotation (rad)")
                .Setter(&UITransform::SetValue<float, &UITransform::rotation>)
            .Property<&UITransform::scale>("Scale")
                .Setter(&UITransform::SetValue<Vector2, &UITransform::scale>);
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
            .Property<&UIImage::color>("Color").ColorRGBA()
            .Property<&UIImage::priority>("Priority");
        return builder.Build();
    }
}
