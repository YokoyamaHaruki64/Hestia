/*=============================================================================

 File   : InspectorUI.cpp
 Desc   : Inspector の標準ウィジェットを描画する

------------------------------------------------------------------------------

 Date   : 2026/12/10
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Editor/InspectorUI.h"

#include <array>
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

        bool IsReadOnly(InspectorItemFlags flags)
        {
            return static_cast<int>(flags) & static_cast<int>(InspectorItemFlags::ReadOnly);
        }

        template<class Draw>
        InspectorEditState DrawWidget(const char* name, InspectorItemFlags flags, Draw draw, bool trackActivity = true)
        {
            // 表示名から独立した ID で描画し、呼び出し元の ID スコープで項目を区別する
            ImGui::TextUnformatted(name);
            const bool editable = !IsReadOnly(flags) && !ImGui::IsItemDisabled();
            ImGui::BeginDisabled(!editable);
            const bool changed = draw();
            const bool active = trackActivity && ImGui::IsItemActive();
            ImGui::EndDisabled();
            return { editable && changed, editable && active };
        }

        template<class T, std::size_t Count, class Draw>
        InspectorEditState DrawComponents(const char* name, T& value, std::array<float, Count> components,
            InspectorItemFlags flags, Draw draw)
        {
            // ImGui には連続した配列を渡し、変更が確定した成分を値へ反映する
            const auto edit = DrawWidget(name, flags, [&] { return draw(components.data()); });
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
            return DrawComponents(name, value, components, flags, [&](float* axes)
            {
                return ImGui::DragScalarN(VALUE_LABEL, ImGuiDataType_Float, axes, static_cast<int>(Count), speed);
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
            return DrawComponents(name, value, components, flags, [&](float* axes)
            {
                return ImGui::SliderScalarN(VALUE_LABEL, ImGuiDataType_Float, axes, static_cast<int>(Count),
                    &context.m_minimum, &context.m_maximum);
            });
        }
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
        });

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
        }, false);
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
        const ImGuiID itemId = ImGui::GetID(VALUE_LABEL);
        const ImGuiID activeId = ImGui::GetActiveID();
        const bool continuing = context.m_itemId == itemId && context.m_activeId == activeId && activeId != 0;
        const Vector3 angles = continuing ? context.m_eulerDegrees : value.QuatToEuler() * degreesPerRadian;
        float axes[]{ angles.x, angles.y, angles.z };
        const auto edit = DrawWidget(name, flags, [&]
        {
            return ImGui::DragFloat3(VALUE_LABEL, axes, context.m_speed, 0.0f, 0.0f, "%.2f deg");
        });

        // 配列でコンテキストを共用するときも、操作中の要素の角度だけを引き継ぐ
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
            [](float* channels) { return ImGui::ColorEdit3(VALUE_LABEL, channels); });
    }

    InspectorEditState ColorRGB(const char* name, Vector3& value, void*, InspectorItemFlags flags)
    {
        return DrawComponents(name, value, std::array{ value.x, value.y, value.z }, flags,
            [](float* channels) { return ImGui::ColorEdit3(VALUE_LABEL, channels); });
    }

    InspectorEditState ColorRGBA(const char* name, Color& value, void*, InspectorItemFlags flags)
    {
        return DrawComponents(name, value, std::array{ value.r, value.g, value.b, value.a }, flags,
            [](float* channels) { return ImGui::ColorEdit4(VALUE_LABEL, channels); });
    }

    InspectorEditState ColorRGBA(const char* name, Vector4& value, void*, InspectorItemFlags flags)
    {
        return DrawComponents(name, value, std::array{ value.x, value.y, value.z, value.w }, flags,
            [](float* channels) { return ImGui::ColorEdit4(VALUE_LABEL, channels); });
    }

    InspectorEditState DropAsset(const char* name, AssetGuid& value, void* ctx, InspectorItemFlags flags)
    {
        // 参照の差し替え可否だけを渡し、読み取り専用でも Material を開けるようにする
        const auto& context = *static_cast<const DropAssetContext*>(ctx);
        ImGui::TextUnformatted(name);
        const bool editable = !IsReadOnly(flags) && !ImGui::IsItemDisabled();
        const bool changed = DrawAssetReference(value, context.m_expectedType, editable, context.m_clearable,
            context.m_editor);
        return { changed, false };
    }
}
