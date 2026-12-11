/*=============================================================================

 File   : InspectorUI.cpp
 Desc   : Inspector の標準ウィジェットを描画する

------------------------------------------------------------------------------

 Date   : 2026/12/10
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Editor/InspectorUI.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <tuple>
#include "Editor/ImGuiUtil.h"
#include "Editor/Panel/AssetReferenceField.h"
#include "imgui_internal.h"

namespace Hestia::InspectorUI
{
    namespace
    {
        constexpr char VALUE_LABEL[] = "##Value";
        constexpr float LABEL_COLUMN_WIDTH = 100.0f;
        constexpr std::size_t FIELD_CELL_COUNT = 4;
        constexpr std::array COMPONENT_LABELS{ "X", "Y", "Z", "W" };
        const std::array SPLIT_COLORS{ ImVec4{ 0.24f, 0.45f, 0.60f, 1.0f }, ImVec4{ 0.24f, 0.49f, 0.38f, 1.0f },
            ImVec4{ 0.56f, 0.42f, 0.22f, 1.0f }, ImVec4{ 0.45f, 0.34f, 0.61f, 1.0f } };

        bool IsReadOnly(InspectorItemFlags flags)
        {
            return static_cast<int>(flags) & static_cast<int>(InspectorItemFlags::ReadOnly);
        }

        template<class Draw>
        InspectorEditState DrawWidget(const char* name, InspectorItemFlags flags, Draw draw,
            bool trackActivity = true, bool fullWidth = false)
        {
            // 固定した名前欄の右に、単体値用の幅でウィジェットを置く
            const auto row = BeginPropertyRow(name);
            const bool editable = !IsReadOnly(flags) && row.m_editable;
            ImGui::BeginDisabled(!editable);
            ImGui::SetCursorScreenPos(row.m_valuePosition);
            ImGui::SetNextItemWidth(fullWidth ? row.m_valueWidth : row.m_cellWidth);
            const bool changed = draw();
            const bool active = trackActivity && ImGui::IsItemActive();
            ImGui::EndDisabled();
            EndPropertyRow();
            return { editable && changed, editable && active };
        }

        template<class T, std::size_t Count, class Draw>
        InspectorEditState DrawComponents(const char* name, T& value, std::array<float, Count> components,
            InspectorItemFlags flags, Draw draw, bool trackActivity = true)
        {
            // 色編集のような複合ウィジェットは値欄全体を使う
            const auto edit = DrawWidget(name, flags, [&] { return draw(components.data()); }, trackActivity, true);
            if (edit.m_changed)
                value = std::make_from_tuple<T>(components);
            return edit;
        }

        template<std::size_t Count, class Draw>
        InspectorEditState DrawAxisWidgets(const char* name, std::array<float, Count>& components,
            InspectorItemFlags flags, Draw draw)
        {
            // 各成分を独立した数値枠に置き、変更とドラッグ中の状態をまとめる
            const auto row = BeginPropertyRow(name);
            const bool editable = !IsReadOnly(flags) && row.m_editable;
            ImGui::BeginDisabled(!editable);
            InspectorEditState edit;
            const float labelSpacing = ImGui::GetStyle().ItemInnerSpacing.x;
            for (std::size_t index = 0; index < Count; ++index)
            {
                const float cellX = row.m_valuePosition.x + static_cast<float>(index) *
                    (row.m_cellWidth + row.m_cellSpacing);
                ImGui::SetCursorScreenPos({ cellX, row.m_valuePosition.y });
                ImGui::PushID(static_cast<int>(index));
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(COMPONENT_LABELS[index]);
                ImGui::SameLine(0.0f, labelSpacing);
                const float inputWidth = std::max(1.0f, row.m_cellWidth - ImGui::CalcTextSize(COMPONENT_LABELS[index]).x -
                    labelSpacing);
                ImGui::SetNextItemWidth(inputWidth);
                edit.m_changed |= draw(&components[index]);
                edit.m_active |= ImGui::IsItemActive();
                ImGui::PopID();
            }
            ImGui::EndDisabled();
            EndPropertyRow();
            edit.m_changed &= editable;
            edit.m_active &= editable;
            return edit;
        }

        template<class T, std::size_t Count, class Draw>
        InspectorEditState DrawAxisComponents(const char* name, T& value, std::array<float, Count> components,
            InspectorItemFlags flags, Draw draw)
        {
            const auto edit = DrawAxisWidgets(name, components, flags, draw);
            if (edit.m_changed)
                value = std::make_from_tuple<T>(components);
            return edit;
        }

        float GetDragSpeed(const void* ctx, float defaultSpeed)
        {
            return ctx ? static_cast<const DragContext*>(ctx)->m_speed : defaultSpeed;
        }

        template<class T, std::size_t Count>
        InspectorEditState DragComponents(const char* name, T& value, std::array<float, Count> components,
            const void* ctx, InspectorItemFlags flags)
        {
            // ベクトルの各軸に同じドラッグ速度を使う
            const float speed = GetDragSpeed(ctx, 0.1f);
            return DrawAxisComponents(name, value, components, flags, [&](float* axis)
            {
                return ImGui::DragFloat(VALUE_LABEL, axis, speed);
            });
        }

        template<class T>
        InspectorEditState SliderScalar(const char* name, T& value, ImGuiDataType type, const void* ctx,
            InspectorItemFlags flags)
        {
            // 入力値と同じ型の上下限を渡す
            const auto& context = *static_cast<const SliderContext<T>*>(ctx);
            return DrawWidget(name, flags, [&]
            {
                return ImGui::SliderScalar(VALUE_LABEL, type, &value, &context.m_minimum, &context.m_maximum);
            });
        }

        template<class T, std::size_t Count>
        InspectorEditState SliderComponents(const char* name, T& value, std::array<float, Count> components,
            const void* ctx, InspectorItemFlags flags)
        {
            // ベクトルは全軸で一組の範囲を共用する
            const auto& context = *static_cast<const SliderContext<float>*>(ctx);
            return DrawAxisComponents(name, value, components, flags, [&](float* axis)
            {
                return ImGui::SliderFloat(VALUE_LABEL, axis, context.m_minimum, context.m_maximum);
            });
        }

        InspectorEditState EditSplitBoundaries(std::span<float> weights, ImVec2 origin, ImVec2 size)
        {
            constexpr float HIT_WIDTH = 8.0f;
            InspectorEditState edit;
            float start = 0.0f;
            for (std::size_t index = 0; index + 1 < weights.size(); ++index)
            {
                // 各境界の操作 ID を固定し、押下位置に関係なくマウスの移動量で編集する
                const float boundary = std::min(start + weights[index], 1.0f);
                ImGui::SetCursorScreenPos({ origin.x + size.x * boundary - HIT_WIDTH * 0.5f, origin.y });
                ImGui::PushID(static_cast<int>(index));
                ImGui::InvisibleButton("##SplitBoundary", { HIT_WIDTH, size.y });
                const bool active = ImGui::IsItemActive();
                const bool dragging = active && !ImGui::IsItemActivated() && ImGui::IsMouseDown(ImGuiMouseButton_Left);
                if (active || ImGui::IsItemHovered())
                    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
                ImGui::PopID();
                edit.m_active |= active;

                // 隣接する区間の合計を保ち、境界が入れ替わらない範囲でそれぞれの重みを更新する
                const float delta = dragging ? ImGui::GetIO().MouseDelta.x : 0.0f;
                if (delta != 0.0f)
                {
                    const float pairWeight = weights[index] + weights[index + 1];
                    const float minimum = std::min(pairWeight * 0.5f, 1.0f / size.x);
                    const float left = std::clamp(weights[index] + delta / size.x, minimum, pairWeight - minimum);
                    if (left != weights[index])
                    {
                        weights[index] = left;
                        weights[index + 1] = pairWeight - left;
                        edit.m_changed = true;
                    }
                }
                start += weights[index];
            }
            return edit;
        }

        float SplitEnd(std::span<const float> weights, std::size_t index, float start)
        {
            return index + 1 == weights.size() ? 1.0f : std::min(start + weights[index], 1.0f);
        }

        void DrawSplitRanges(std::span<const float> weights, float minimum, float maximum,
            const char* unit, const char* rangeLabel)
        {
            // 狭いパネルでは列数を減らし、帯の目盛りの間隔に関係なく全区間を表示する
            const float preferredWidth = ImGui::GetFontSize() * 8.5f;
            const int columns = std::clamp(static_cast<int>(ImGui::GetContentRegionAvail().x / preferredWidth),
                1, static_cast<int>(std::min<std::size_t>(weights.size(), IMGUI_TABLE_MAX_COLUMNS)));
            constexpr auto tableFlags = ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_NoSavedSettings |
                ImGuiTableFlags_BordersInnerV;
            if (!ImGui::BeginTable("##SplitRanges", columns, tableFlags))
                return;

            // 同じ色の帯と対応付け、各区間の両端を目盛りと同じ精度で表示する
            float start = 0.0f;
            for (std::size_t index = 0; index < weights.size(); ++index)
            {
                const bool visible = ImGui::TableNextColumn();
                const float end = SplitEnd(weights, index, start);
                if (visible)
                {
                    const auto cell = ImGui::GetCursorScreenPos();
                    constexpr float lineHeight = 2.0f;
                    const float right = cell.x + ImGui::GetContentRegionAvail().x;
                    ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, ImGui::GetColorU32(ImGuiCol_FrameBg));
                    ImGui::GetWindowDrawList()->AddRectFilled(cell, { right, cell.y + lineHeight },
                        ImGui::GetColorU32(SPLIT_COLORS[index % SPLIT_COLORS.size()]));
                    ImGui::Dummy({ 0.0f, lineHeight });

                    ImGui::PushTextWrapPos(0.0f);
                    ImGui::Text("%s %zu", rangeLabel, index);
                    ImGui::Text("%.4g - %.4g%s", std::lerp(minimum, maximum, start),
                        std::lerp(minimum, maximum, end), unit);
                    ImGui::PopTextWrapPos();
                }
                start = end;
            }
            ImGui::EndTable();
        }
    }

    PropertyRowLayout BeginPropertyRow(const char* name)
    {
        return BeginPropertyRow(std::string_view{ name });
    }

    PropertyRowLayout BeginPropertyRow(std::string_view name)
    {
        // Inspector の横幅を基準に値欄を確保し、通常幅では名前欄を 100 px に固定する
        ImGui::BeginGroup();
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const float available = ImGui::GetContentRegionAvail().x;
        const float spacing = ImGui::GetStyle().ItemSpacing.x;
        const float minimumValueWidth = ImGui::GetFrameHeight() * 2.0f;
        const float labelWidth = std::min(LABEL_COLUMN_WIDTH, std::max(0.0f, available - minimumValueWidth - spacing));
        const float valueWidth = std::max(1.0f, available - labelWidth - spacing);
        const float cellSpacing = spacing;
        const float cellWidth = std::max(1.0f,
            (valueWidth - cellSpacing * static_cast<float>(FIELD_CELL_COUNT - 1)) / FIELD_CELL_COUNT);
        const float lineHeight = ImGui::GetFrameHeight();

        // 長い名前を列内で切り、Dummy で disabled 状態と行の高さを記録する
        const ImVec2 clipMin{ origin.x, origin.y };
        const ImVec2 clipMax{ origin.x + labelWidth, origin.y + lineHeight };
        auto* draw = ImGui::GetWindowDrawList();
        draw->PushClipRect(clipMin, clipMax, true);
        draw->AddText({ origin.x + ImGui::GetStyle().FramePadding.x,
            origin.y + (lineHeight - ImGui::GetTextLineHeight()) * 0.5f }, ImGui::GetColorU32(ImGuiCol_Text), name.data(),
            name.data() + name.size());
        draw->PopClipRect();
        ImGui::Dummy({ labelWidth, lineHeight });
        const bool editable = !ImGui::IsItemDisabled();

        const ImVec2 valuePosition{ origin.x + labelWidth + spacing, origin.y };
        ImGui::SetCursorScreenPos(valuePosition);
        return { valuePosition, valueWidth, cellWidth, cellSpacing, editable };
    }

    void EndPropertyRow()
    {
        ImGui::EndGroup();
    }

    InspectorEditState Header(const char* name)
    {
        ImGui::SeparatorText(name);
        return {};
    }

    InspectorEditState Checkbox(const char* name, bool& value, void*, InspectorItemFlags flags)
    {
        return DrawWidget(name, flags, [&] { return ImGui::Checkbox(VALUE_LABEL, &value); }, false);
    }

    InspectorEditState InputText(const char* name, std::string& value, void* ctx, InspectorItemFlags flags)
    {
        // 同じ入力欄の操作が続く間だけ、確定前の文字列を借りる
        auto& context = *static_cast<InputTextContext*>(ctx);
        const ImGuiID itemId = ImGui::GetID(VALUE_LABEL);
        const bool continuing = context.m_itemId == itemId && ImGui::GetActiveID() == itemId;
        std::string initialValue = continuing ? std::string{} : value;
        auto& buffer = continuing ? context.m_buffer : initialValue;
        const auto edit = DrawWidget(name, flags, [&]
        {
            return ImGuiUtil::InputText(VALUE_LABEL, buffer, ImGuiInputTextFlags_EnterReturnsTrue);
        }, true, true);

        // 確定後の値だけを返し、ほかの要素の入力バッファは保持する
        if (edit.m_changed)
            value = buffer;
        if (edit.m_active && !continuing)
        {
            context.m_buffer = std::move(initialValue);
            context.m_itemId = itemId;
        }
        else if (!edit.m_active && context.m_itemId == itemId)
            context.m_itemId = 0;
        return edit;
    }

    InspectorEditState InputInt32(const char* name, std::int32_t& value, void*, InspectorItemFlags flags)
    {
        return DrawWidget(name, flags, [&] { return ImGui::InputScalar(VALUE_LABEL, ImGuiDataType_S32, &value); },
            false);
    }

    InspectorEditState InputUInt32(const char* name, std::uint32_t& value, void*, InspectorItemFlags flags)
    {
        return DrawWidget(name, flags, [&] { return ImGui::InputScalar(VALUE_LABEL, ImGuiDataType_U32, &value); },
            false);
    }

    InspectorEditState ComboInt32(const char* name, std::int32_t& value, void* ctx, InspectorItemFlags flags)
    {
        // 選択肢の添字を値として返し、一回の選択を一件の編集にする
        const auto choices = static_cast<const ComboContext*>(ctx)->m_choices;
        return DrawWidget(name, flags, [&]
        {
            return ImGui::Combo(VALUE_LABEL, &value, choices.data(), static_cast<int>(choices.size()));
        }, false, true);
    }

    InspectorEditState DragFloat(const char* name, float& value, void* ctx, InspectorItemFlags flags)
    {
        const float speed = GetDragSpeed(ctx, 0.01f);
        return DrawWidget(name, flags, [&] { return ImGui::DragFloat(VALUE_LABEL, &value, speed); });
    }

    InspectorEditState DragVector2(const char* name, Vector2& value, void* ctx, InspectorItemFlags flags)
    {
        return DragComponents(name, value, std::array{ value.x, value.y }, ctx, flags);
    }

    InspectorEditState DragVector3(const char* name, Vector3& value, void* ctx, InspectorItemFlags flags)
    {
        return DragComponents(name, value, std::array{ value.x, value.y, value.z }, ctx, flags);
    }

    InspectorEditState DragVector4(const char* name, Vector4& value, void* ctx, InspectorItemFlags flags)
    {
        return DragComponents(name, value, std::array{ value.x, value.y, value.z, value.w }, ctx, flags);
    }

    InspectorEditState DragRotation(const char* name, Quaternion& value, void* ctx, InspectorItemFlags flags)
    {
        // 操作中は入力した Euler 角を保持し、Quaternion からの逆変換で表示が飛ぶのを防ぐ
        constexpr float degreesPerRadian = 180.0f / std::numbers::pi_v<float>;
        auto& context = *static_cast<DragRotationContext*>(ctx);
        const ImGuiID itemId = ImGui::GetID(name);
        const ImGuiID activeId = ImGui::GetActiveID();
        const bool continuing = context.m_itemId == itemId && context.m_activeId == activeId && activeId != 0;
        const Vector3 angles = continuing ? context.m_eulerDegrees : value.QuatToEuler() * degreesPerRadian;
        auto axes = std::array{ angles.x, angles.y, angles.z };
        const auto edit = DrawAxisWidgets(name, axes, flags, [&](float* axis)
        {
            return ImGui::DragFloat(VALUE_LABEL, axis, context.m_speed, 0.0f, 0.0f, "%.2f");
        });

        // 同じ Property のいずれかの軸を操作している間は入力角を保持する
        const Vector3 edited{ axes[0], axes[1], axes[2] };
        if (edit.m_active)
        {
            context.m_eulerDegrees = edited;
            context.m_itemId = itemId;
            context.m_activeId = ImGui::GetActiveID();
        }
        else if (context.m_itemId == itemId)
            context.m_itemId = 0;
        if (edit.m_changed)
            value = Quaternion::EulerToQuat(edited / degreesPerRadian);
        return edit;
    }

    InspectorEditState SliderFloat(const char* name, float& value, void* ctx, InspectorItemFlags flags)
    {
        return SliderScalar(name, value, ImGuiDataType_Float, ctx, flags);
    }

    InspectorEditState SliderInt32(const char* name, std::int32_t& value, void* ctx, InspectorItemFlags flags)
    {
        return SliderScalar(name, value, ImGuiDataType_S32, ctx, flags);
    }

    InspectorEditState SliderUInt32(const char* name, std::uint32_t& value, void* ctx, InspectorItemFlags flags)
    {
        return SliderScalar(name, value, ImGuiDataType_U32, ctx, flags);
    }

    InspectorEditState SliderVector2(const char* name, Vector2& value, void* ctx, InspectorItemFlags flags)
    {
        return SliderComponents(name, value, std::array{ value.x, value.y }, ctx, flags);
    }

    InspectorEditState SliderVector3(const char* name, Vector3& value, void* ctx, InspectorItemFlags flags)
    {
        return SliderComponents(name, value, std::array{ value.x, value.y, value.z }, ctx, flags);
    }

    InspectorEditState SliderVector4(const char* name, Vector4& value, void* ctx, InspectorItemFlags flags)
    {
        return SliderComponents(name, value, std::array{ value.x, value.y, value.z, value.w }, ctx, flags);
    }

    InspectorEditState ColorRGB(const char* name, Color& value, void*, InspectorItemFlags flags)
    {
        // RGB だけを渡し、元のアルファ値を配列に残す
        return DrawComponents(name, value, std::array{ value.r, value.g, value.b, value.a }, flags,
            [](float* channels) { return ImGui::ColorEdit3(VALUE_LABEL, channels); }, false);
    }

    InspectorEditState ColorRGB(const char* name, Vector3& value, void*, InspectorItemFlags flags)
    {
        return DrawComponents(name, value, std::array{ value.x, value.y, value.z }, flags,
            [](float* channels) { return ImGui::ColorEdit3(VALUE_LABEL, channels); }, false);
    }

    InspectorEditState ColorRGBA(const char* name, Color& value, void*, InspectorItemFlags flags)
    {
        return DrawComponents(name, value, std::array{ value.r, value.g, value.b, value.a }, flags,
            [](float* channels) { return ImGui::ColorEdit4(VALUE_LABEL, channels); }, false);
    }

    InspectorEditState ColorRGBA(const char* name, Vector4& value, void*, InspectorItemFlags flags)
    {
        return DrawComponents(name, value, std::array{ value.x, value.y, value.z, value.w }, flags,
            [](float* channels) { return ImGui::ColorEdit4(VALUE_LABEL, channels); }, false);
    }

    InspectorEditState DropAsset(const char* name, AssetGuid& value, void* ctx, InspectorItemFlags flags)
    {
        // 参照の差し替え可否だけを渡し、読み取り専用でも Material を開けるようにする
        const auto& context = *static_cast<const DropAssetContext*>(ctx);
        const auto row = BeginPropertyRow(name);
        const bool editable = !IsReadOnly(flags) && row.m_editable;
        ImGui::SetCursorScreenPos(row.m_valuePosition);
        const bool changed = DrawAssetReference(value, context.m_expectedType, editable, context.m_clearable,
            context.m_editor);
        EndPropertyRow();
        return { editable && changed, false };
    }

    InspectorEditState Split(const char* name, std::span<float> weights, float minimum,
        float maximum, const char* unit, InspectorItemFlags flags, const char* rangeLabel)
    {
        const auto row = BeginPropertyRow(name);
        const bool editable = !IsReadOnly(flags) && row.m_editable;
        ImGui::SetCursorScreenPos(row.m_valuePosition);
        if (weights.empty() || !std::isfinite(minimum) || !std::isfinite(maximum) || minimum >= maximum)
        {
            ImGui::TextDisabled("No range");
            EndPropertyRow();
            return {};
        }

        // 帯の位置を確定し、編集できる場合は描画前に境界のドラッグを反映する
        const auto origin = row.m_valuePosition;
        const ImVec2 size{ row.m_valueWidth, ImGui::GetFrameHeight() * 1.8f };
        if (size.x <= 0.0f)
        {
            EndPropertyRow();
            return {};
        }

        InspectorEditState edit;
        if (editable)
            edit = EditSplitBoundaries(weights, origin, size);
        ImGui::SetCursorScreenPos(origin);
        ImGui::Dummy({ size.x, size.y + ImGui::GetTextLineHeightWithSpacing() });

        // 端の目盛りの場所を確保し、重なる中間のラベルを省略する
        auto* draw = ImGui::GetWindowDrawList();
        const ImU32 textColor = ImGui::GetColorU32(ImGuiCol_Text);
        const float barBottom = origin.y + size.y;
        const float tickY = barBottom + ImGui::GetStyle().ItemInnerSpacing.y;
        const float spacing = ImGui::GetStyle().ItemInnerSpacing.x;
        char lastText[48];
        std::snprintf(lastText, sizeof(lastText), "%.4g%s", maximum, unit);
        const float lastTextX = std::max(origin.x, origin.x + size.x - ImGui::CalcTextSize(lastText).x);
        draw->AddText({ lastTextX, tickY }, textColor, lastText);

        char firstText[48];
        std::snprintf(firstText, sizeof(firstText), "%.4g%s", minimum, unit);
        float nextTickX = origin.x + ImGui::CalcTextSize(firstText).x + spacing;
        if (nextTickX <= lastTextX)
            draw->AddText({ origin.x, tickY }, textColor, firstText);

        float start = 0.0f;
        for (std::size_t index = 0; index < weights.size(); ++index)
        {
            // 区間の長さは重みから求め、内部の境界だけにドラッグ位置を示す線を引く
            const float end = SplitEnd(weights, index, start);
            const float left = origin.x + start * size.x;
            const float right = origin.x + end * size.x;
            draw->AddRectFilled({ left, origin.y }, { right, barBottom },
                ImGui::GetColorU32(SPLIT_COLORS[index % SPLIT_COLORS.size()]));

            char percent[24];
            std::snprintf(percent, sizeof(percent), "%.0f%%", weights[index] * 100.0f);
            const auto textSize = ImGui::CalcTextSize(percent);
            if (textSize.x + spacing * 2.0f <= right - left)
                draw->AddText({ (left + right - textSize.x) * 0.5f, origin.y + (size.y - textSize.y) * 0.5f },
                    textColor, percent);

            if (index != 0)
            {
                draw->AddLine({ left, origin.y }, { left, barBottom }, textColor, 2.0f);
                char tick[48];
                std::snprintf(tick, sizeof(tick), "%.4g%s", std::lerp(minimum, maximum, start), unit);
                const float tickWidth = ImGui::CalcTextSize(tick).x;
                const float tickX = left - tickWidth * 0.5f;
                if (tickX >= nextTickX && tickX + tickWidth + spacing <= lastTextX)
                {
                    draw->AddText({ tickX, tickY }, textColor, tick);
                    nextTickX = tickX + tickWidth + spacing;
                }
            }
            start = end;
        }

        ImGui::Spacing();
        DrawSplitRanges(weights, minimum, maximum, unit, rangeLabel);
        EndPropertyRow();
        return edit;
    }
}
