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

        template<class Draw>
        InspectorEditState DrawWidget(const char* name, InspectorItemFlags flags, Draw draw,
            bool trackActivity = true, bool fullWidth = false)
        {
            // 固定した名前欄の右に、単体値用の幅でウィジェットを置く
            const auto row = BeginPropertyRow(name);
            const bool editable = !IsReadOnly(flags) && row.editable;
            ImGui::BeginDisabled(!editable);
            ImGui::SetCursorScreenPos(row.valuePosition);
            ImGui::SetNextItemWidth(fullWidth ? row.valueWidth : row.cellWidth);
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
            if (edit.changed)
                value = std::make_from_tuple<T>(components);
            return edit;
        }

        // ImGui は渡した値をそのまま画面の色として扱うため、sRGB に変えて渡す。
        // 往復の誤差で値が変わらないよう、編集されたときだけリニアへ戻す
        template<class Draw>
        InspectorEditState EditLinearColor(const char* name, Color& value, InspectorItemFlags flags, Draw draw)
        {
            auto shown = value.ToSRGB();
            const auto edit = DrawComponents(name, shown, std::array{ shown.r, shown.g, shown.b, shown.a }, flags, draw, false);
            if (edit.changed)
                value = Color::FromSRGB(shown);
            return edit;
        }

        template<std::size_t Count, class Draw>
        InspectorEditState DrawAxisWidgets(const char* name, std::array<float, Count>& components,
            InspectorItemFlags flags, Draw draw)
        {
            // 各成分を独立した数値枠に置き、変更とドラッグ中の状態をまとめる
            const auto row = BeginPropertyRow(name);
            const bool editable = !IsReadOnly(flags) && row.editable;
            ImGui::BeginDisabled(!editable);
            InspectorEditState edit;
            const float labelSpacing = ImGui::GetStyle().ItemInnerSpacing.x;
            for (std::size_t index = 0; index < Count; ++index)
            {
                const float cellX = row.valuePosition.x + static_cast<float>(index) *
                    (row.cellWidth + row.cellSpacing);
                ImGui::SetCursorScreenPos({ cellX, row.valuePosition.y });
                ImGui::PushID(static_cast<int>(index));
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(COMPONENT_LABELS[index]);
                ImGui::SameLine(0.0f, labelSpacing);
                const float inputWidth = std::max(1.0f, row.cellWidth - ImGui::CalcTextSize(COMPONENT_LABELS[index]).x -
                    labelSpacing);
                ImGui::SetNextItemWidth(inputWidth);
                edit.changed |= draw(&components[index]);
                edit.active |= ImGui::IsItemActive();
                ImGui::PopID();
            }
            ImGui::EndDisabled();
            EndPropertyRow();
            edit.changed &= editable;
            edit.active &= editable;
            return edit;
        }

        template<class T, std::size_t Count, class Draw>
        InspectorEditState DrawAxisComponents(const char* name, T& value, std::array<float, Count> components,
            InspectorItemFlags flags, Draw draw)
        {
            const auto edit = DrawAxisWidgets(name, components, flags, draw);
            if (edit.changed)
                value = std::make_from_tuple<T>(components);
            return edit;
        }

        template<class T, std::size_t Count>
        InspectorEditState DragComponents(const char* name, T& value, std::array<float, Count> components,
            float speed, InspectorItemFlags flags)
        {
            // ベクトルの各軸に同じドラッグ速度を使う
            return DrawAxisComponents(name, value, components, flags, [&](float* axis)
            {
                return ImGui::DragFloat(VALUE_LABEL, axis, speed);
            });
        }

        template<class T>
        InspectorEditState SliderScalar(const char* name, T& value, ImGuiDataType type, T minimum, T maximum,
            InspectorItemFlags flags)
        {
            // 入力値と同じ型の上下限を渡す
            return DrawWidget(name, flags, [&]
            {
                return ImGui::SliderScalar(VALUE_LABEL, type, &value, &minimum, &maximum);
            });
        }

        template<class T, std::size_t Count>
        InspectorEditState SliderComponents(const char* name, T& value, std::array<float, Count> components,
            float minimum, float maximum, InspectorItemFlags flags)
        {
            // ベクトルは全軸で一組の範囲を共用する
            return DrawAxisComponents(name, value, components, flags, [&](float* axis)
            {
                return ImGui::SliderFloat(VALUE_LABEL, axis, minimum, maximum);
            });
        }

        template<std::size_t Size>
        InspectorEditState DragMatrixRows(const char* name, float (&rows)[Size][Size], float speed, InspectorItemFlags flags)
        {
            // 行ごとに同じ数値枠の並びで描き、1 行目にだけ名前を出す
            InspectorEditState edit;
            for (std::size_t row = 0; row < Size; ++row)
            {
                ImGui::PushID(static_cast<int>(row));
                std::array<float, Size> components{};
                std::copy(std::begin(rows[row]), std::end(rows[row]), components.begin());
                const auto rowEdit = DrawAxisWidgets(row == 0 ? name : "", components, flags, [&](float* axis)
                {
                    return ImGui::DragFloat(VALUE_LABEL, axis, speed);
                });
                if (rowEdit.changed)
                    std::copy(components.begin(), components.end(), rows[row]);
                edit.changed |= rowEdit.changed;
                edit.active |= rowEdit.active;
                ImGui::PopID();
            }
            return edit;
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
                edit.active |= active;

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
                        edit.changed = true;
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

    InspectorEditState Checkbox(const char* name, bool& value, InspectorItemFlags flags)
    {
        return DrawWidget(name, flags, [&] { return ImGui::Checkbox(VALUE_LABEL, &value); }, false);
    }

    InspectorEditState InputText(const char* name, std::string& value, InputTextState& context, InspectorItemFlags flags)
    {
        // 同じ入力欄の操作が続く間だけ、確定前の文字列を借りる
        const ImGuiID itemId = ImGui::GetID(VALUE_LABEL);
        const bool continuing = context.itemId == itemId && ImGui::GetActiveID() == itemId;
        std::string initialValue = continuing ? std::string{} : value;
        auto& buffer = continuing ? context.buffer : initialValue;
        const auto edit = DrawWidget(name, flags, [&]
        {
            return ImGuiUtil::InputText(VALUE_LABEL, buffer, ImGuiInputTextFlags_EnterReturnsTrue);
        }, true, true);

        // 確定後の値だけを返し、ほかの要素の入力バッファは保持する
        if (edit.changed)
            value = buffer;
        if (edit.active && !continuing)
        {
            context.buffer = std::move(initialValue);
            context.itemId = itemId;
        }
        else if (!edit.active && context.itemId == itemId)
            context.itemId = 0;
        return edit;
    }

    InspectorEditState InputInt32(const char* name, std::int32_t& value, InspectorItemFlags flags)
    {
        return DrawWidget(name, flags, [&] { return ImGui::InputScalar(VALUE_LABEL, ImGuiDataType_S32, &value); },
            false);
    }

    InspectorEditState InputUInt32(const char* name, std::uint32_t& value, InspectorItemFlags flags)
    {
        return DrawWidget(name, flags, [&] { return ImGui::InputScalar(VALUE_LABEL, ImGuiDataType_U32, &value); },
            false);
    }

    InspectorEditState ComboInt32(const char* name, std::int32_t& value, std::span<const char* const> choices,
        InspectorItemFlags flags)
    {
        // 選択肢の添字を値として返し、一回の選択を一件の編集にする
        return DrawWidget(name, flags, [&]
        {
            return ImGui::Combo(VALUE_LABEL, &value, choices.data(), static_cast<int>(choices.size()));
        }, false, true);
    }

    InspectorEditState DragInt32(const char* name, std::int32_t& value, InspectorItemFlags flags)
    {
        return DrawWidget(name, flags, [&] { return ImGui::DragInt(VALUE_LABEL, &value); });
    }

    InspectorEditState DragInt64(const char* name, std::int64_t& value, InspectorItemFlags flags)
    {
        return DrawWidget(name, flags, [&] { return ImGui::DragScalar(VALUE_LABEL, ImGuiDataType_S64, &value); });
    }

    InspectorEditState DragUInt64(const char* name, std::uint64_t& value, InspectorItemFlags flags)
    {
        return DrawWidget(name, flags, [&] { return ImGui::DragScalar(VALUE_LABEL, ImGuiDataType_U64, &value); });
    }

    InspectorEditState DragDouble(const char* name, double& value, double speed, InspectorItemFlags flags)
    {
        return DrawWidget(name, flags, [&]
        {
            return ImGui::DragScalar(VALUE_LABEL, ImGuiDataType_Double, &value, static_cast<float>(speed), nullptr, nullptr, "%.6g");
        });
    }

    InspectorEditState DragMatrix(const char* name, Matrix3x3& value, float speed, InspectorItemFlags flags)
    {
        return DragMatrixRows(name, value.m, speed, flags);
    }

    InspectorEditState DragMatrix(const char* name, Matrix4x4& value, float speed, InspectorItemFlags flags)
    {
        return DragMatrixRows(name, value.m, speed, flags);
    }

    InspectorEditState DragFloat(const char* name, float& value, float speed, InspectorItemFlags flags)
    {
        return DrawWidget(name, flags, [&] { return ImGui::DragFloat(VALUE_LABEL, &value, speed); });
    }

    InspectorEditState DragVector2(const char* name, Vector2& value, float speed, InspectorItemFlags flags)
    {
        return DragComponents(name, value, std::array{ value.x, value.y }, speed, flags);
    }

    InspectorEditState DragVector3(const char* name, Vector3& value, float speed, InspectorItemFlags flags)
    {
        return DragComponents(name, value, std::array{ value.x, value.y, value.z }, speed, flags);
    }

    InspectorEditState DragVector4(const char* name, Vector4& value, float speed, InspectorItemFlags flags)
    {
        return DragComponents(name, value, std::array{ value.x, value.y, value.z, value.w }, speed, flags);
    }

    InspectorEditState DragRotation(const char* name, Quaternion& value, DragRotationState& context, float speed,
        InspectorItemFlags flags)
    {
        // 操作中は入力した Euler 角を保持し、Quaternion からの逆変換で表示が飛ぶのを防ぐ
        constexpr float degreesPerRadian = 180.0f / std::numbers::pi_v<float>;
        const ImGuiID itemId = ImGui::GetID(name);
        const ImGuiID activeId = ImGui::GetActiveID();
        const bool continuing = context.itemId == itemId && context.activeId == activeId && activeId != 0;
        const Vector3 angles = continuing ? context.eulerDegrees : value.QuatToEuler() * degreesPerRadian;
        auto axes = std::array{ angles.x, angles.y, angles.z };
        const auto edit = DrawAxisWidgets(name, axes, flags, [&](float* axis)
        {
            return ImGui::DragFloat(VALUE_LABEL, axis, speed, 0.0f, 0.0f, "%.2f");
        });

        // 同じ Property のいずれかの軸を操作している間は入力角を保持する
        const Vector3 edited{ axes[0], axes[1], axes[2] };
        if (edit.active)
        {
            context.eulerDegrees = edited;
            context.itemId = itemId;
            context.activeId = ImGui::GetActiveID();
        }
        else if (context.itemId == itemId)
            context.itemId = 0;
        if (edit.changed)
            value = Quaternion::EulerToQuat(edited / degreesPerRadian);
        return edit;
    }

    InspectorEditState SliderFloat(const char* name, float& value, float minimum, float maximum, InspectorItemFlags flags)
    {
        return SliderScalar(name, value, ImGuiDataType_Float, minimum, maximum, flags);
    }

    InspectorEditState SliderInt32(const char* name, std::int32_t& value, std::int32_t minimum, std::int32_t maximum,
        InspectorItemFlags flags)
    {
        return SliderScalar(name, value, ImGuiDataType_S32, minimum, maximum, flags);
    }

    InspectorEditState SliderUInt32(const char* name, std::uint32_t& value, std::uint32_t minimum, std::uint32_t maximum,
        InspectorItemFlags flags)
    {
        return SliderScalar(name, value, ImGuiDataType_U32, minimum, maximum, flags);
    }

    InspectorEditState SliderVector2(const char* name, Vector2& value, float minimum, float maximum, InspectorItemFlags flags)
    {
        return SliderComponents(name, value, std::array{ value.x, value.y }, minimum, maximum, flags);
    }

    InspectorEditState SliderVector3(const char* name, Vector3& value, float minimum, float maximum, InspectorItemFlags flags)
    {
        return SliderComponents(name, value, std::array{ value.x, value.y, value.z }, minimum, maximum, flags);
    }

    InspectorEditState SliderVector4(const char* name, Vector4& value, float minimum, float maximum, InspectorItemFlags flags)
    {
        return SliderComponents(name, value, std::array{ value.x, value.y, value.z, value.w }, minimum, maximum, flags);
    }

    InspectorEditState ColorRGB(const char* name, Color& value, InspectorItemFlags flags)
    {
        return EditLinearColor(name, value, flags, [](float* channels) { return ImGui::ColorEdit3(VALUE_LABEL, channels); });
    }

    InspectorEditState ColorRGB(const char* name, Vector3& value, InspectorItemFlags flags)
    {
        return DrawComponents(name, value, std::array{ value.x, value.y, value.z }, flags,
            [](float* channels) { return ImGui::ColorEdit3(VALUE_LABEL, channels); }, false);
    }

    InspectorEditState ColorRGBA(const char* name, Color& value, InspectorItemFlags flags)
    {
        return EditLinearColor(name, value, flags, [](float* channels) { return ImGui::ColorEdit4(VALUE_LABEL, channels); });
    }

    InspectorEditState ColorHDR(const char* name, HDRColor& value, InspectorItemFlags flags)
    {
        // 色と強さを別々に持つので、強さを変えても選んだ色は変わらない
        ImGui::PushID("Color");
        auto edit = ColorRGB(name, value.color, flags);
        ImGui::PopID();
        ImGui::PushID("Intensity");
        const auto intensity = DragFloat("  Intensity", value.intensity, 0.05f, flags);
        ImGui::PopID();
        edit.changed |= intensity.changed;
        edit.active |= intensity.active;
        return edit;
    }

    InspectorEditState ColorRGBA(const char* name, Vector4& value, InspectorItemFlags flags)
    {
        return DrawComponents(name, value, std::array{ value.x, value.y, value.z, value.w }, flags,
            [](float* channels) { return ImGui::ColorEdit4(VALUE_LABEL, channels); }, false);
    }

    InspectorEditState DropAsset(const char* name, AssetGuid& value, AssetType expectedType, Editor* editor,
        InspectorItemFlags flags)
    {
        // 参照の差し替え可否だけを渡し、読み取り専用でも Material を開けるようにする
        const auto row = BeginPropertyRow(name);
        const bool editable = !IsReadOnly(flags) && row.editable;
        ImGui::SetCursorScreenPos(row.valuePosition);
        const bool changed = DrawAssetReference(value, expectedType, editable, true, editor);
        EndPropertyRow();
        return { editable && changed, false };
    }

    InspectorEditState Split(const char* name, std::span<float> weights, float minimum,
        float maximum, const char* unit, InspectorItemFlags flags, const char* rangeLabel)
    {
        const auto row = BeginPropertyRow(name);
        const bool editable = !IsReadOnly(flags) && row.editable;
        ImGui::SetCursorScreenPos(row.valuePosition);
        if (weights.empty() || !std::isfinite(minimum) || !std::isfinite(maximum) || minimum >= maximum)
        {
            ImGui::TextDisabled("No range");
            EndPropertyRow();
            return {};
        }

        // 帯の位置を確定し、編集できる場合は描画前に境界のドラッグを反映する
        const auto origin = row.valuePosition;
        const ImVec2 size{ row.valueWidth, ImGui::GetFrameHeight() * 1.8f };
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
