/*=============================================================================

 File   : TransformInspector.cpp
 Desc   : Transform の Inspector の定義と、Scale の連動欄を定義する。

------------------------------------------------------------------------------

 Date   : 2026/12/20
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "ECSProcess/Transform/TransformProcess.h"

#include <unordered_set>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include "ECS/ECSSystem.h"
#include "Log/Logger.h"
#include "ECSProcess/Transform/EntityHierarchy.h"
#include "API/ECSProcess/TransformAPI.h"
#include "Editor/InspectorBuilder.h"
#include "Editor/InspectorUI.h"
#include "imgui_internal.h"

namespace Hestia
{
    namespace
    {
        struct ScaleLinkContext
        {
            float speed = 0.1f;                         // 各軸のドラッグの速さ
            Vector3 start{};
            ImGuiID activeId = 0;
            bool linked = false;
        };

        InspectorEditState DrawScale(const char* name, Vector3& value, ScaleLinkContext& context, InspectorItemFlags flags)
        {

            // ゼロをまたぐ操作でも最初の比率を使えるよう、操作の開始値を覚える
            const Vector3 before = value;
            const ImGuiID previousId = ImGui::GetActiveID();
            const auto edit = InspectorUI::DragVector3(name, value, context.speed, flags);
            const ImGuiID activeId = edit.active ? ImGui::GetActiveID() : 0;
            if (context.activeId == 0 || context.activeId != previousId ||
                (activeId != 0 && activeId != previousId))
                context.start = before;
            context.activeId = activeId;

            // 4 枠目を Link のチェックボックスとして使い、値と同じ行に置く
            ImGui::SameLine();
            ImGui::BeginDisabled(IsReadOnly(flags));
            ImGui::Checkbox("##LinkXYZ", &context.linked);
            ImGui::SetItemTooltip("Link XYZ");
            ImGui::EndDisabled();

            if (!edit.changed || !context.linked)
                return edit;

            // 操作軸の倍率を残りの軸へ適用する。操作軸がゼロから始まったときは倍率を求めない
            constexpr std::array axes{ &Vector3::x, &Vector3::y, &Vector3::z };
            for (const auto axis : axes)
            {
                if (before.*axis == value.*axis)
                    continue;

                const float start = context.start.*axis;
                if (start == 0.0f)
                    break;

                const double ratio = static_cast<double>(value.*axis) / start;
                for (const auto other : axes)
                    if (other != axis)
                        value.*other = static_cast<float>(context.start.*other * ratio);
                break;
            }
            return edit;
        }
    }

    InspectorLayout TransformProcess::BuildInspector(InspectorBuilder builder)
    {
        // 編集と履歴適用を Local Setter に統一し、子孫まで行列を無効化する
        builder
            .Property<&Transform::localPosition>("Position")
                .Setter(&TransformProcess::SetLocalPosition)
            .Property<&Transform::localRotation>("Rotation")
                .Setter(&TransformProcess::SetLocalRotation)
            .Property<&Transform::localScale>("Scale")
                .Custom([context = ScaleLinkContext{}](EntityHandle, const char* name, Vector3& value,
                    InspectorItemFlags flags) mutable { return DrawScale(name, value, context, flags); })
                .Setter(&TransformProcess::SetLocalScale);
        return builder.Build();
    }
}
