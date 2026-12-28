/*=============================================================================

 File   : MaterialPropertyField.cpp
 Desc   : シェーダーのPropertiesを編集する共通の欄

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Editor/Panel/MaterialPropertyField.h"

#include <type_traits>
#include <variant>

#include "Asset/AssetSystem.h"
#include "Asset/PropertyLayout.h"
#include "Asset/PropertyValues.h"
#include "Editor/InspectorUI.h"

namespace Hestia
{
    namespace
    {
        // Property の値を、型と範囲に合う欄で編集する
        InspectorEditState DrawMaterialProperty(const MaterialPropertyDesc& property, MaterialPropertyValue& value,
            InspectorItemFlags flags)
        {
            const char* name = (property.displayName.empty() ? property.name : property.displayName).c_str();
            ImGui::PushID(property.name.c_str());
            const auto result = std::visit([&](auto& item) -> InspectorEditState
            {
                using Value = std::decay_t<decltype(item)>;
                using namespace InspectorUI;
                if constexpr (std::same_as<Value, bool>)
                    return Checkbox(name, item, flags);
                else if constexpr (std::same_as<Value, std::int32_t>)
                    return DragInt32(name, item, flags);
                else if constexpr (std::same_as<Value, float>)
                {
                    if (!property.range)
                        return DragFloat(name, item, 0.01f, flags);
                    // 範囲の幅がない Property は値を表示するだけにする
                    const auto [minimum, maximum] = *property.range;
                    return SliderFloat(name, item, minimum, maximum, minimum == maximum ? InspectorItemFlags::ReadOnly : flags);
                }
                else if constexpr (std::same_as<Value, Vector2>)
                    return DragVector2(name, item, 0.01f, flags);
                else if constexpr (std::same_as<Value, Vector3>)
                    return DragVector3(name, item, 0.01f, flags);
                else if constexpr (std::same_as<Value, Vector4>)
                    return DragVector4(name, item, 0.01f, flags);
                else if constexpr (std::same_as<Value, Color>)
                    return ColorRGBA(name, item, flags);
                else if constexpr (std::same_as<Value, HDRColor>)
                    return ColorHDR(name, item, flags);
                else if constexpr (std::same_as<Value, Matrix3x3> || std::same_as<Value, Matrix4x4>)
                    return DragMatrix(name, item, 0.01f, flags);
                else
                {
                    // Texture は参照欄で選び、読み込めた場合だけ値を差し替える
                    auto guid = AssetSystem::GetReference(item);
                    const auto edit = DropAsset(name, guid, AssetType::Texture, nullptr, flags);
                    if (!edit.changed)
                        return edit;
                    const auto texture = guid ? AssetSystem::Load<Texture>(guid) : AssetHandle<Texture>{};
                    if (guid && !texture.IsValid())
                        return {};
                    item = texture;
                    return edit;
                }
            }, value);
            ImGui::PopID();
            return result;
        }
    }

    InspectorEditState DrawPropertyValues(const PropertyLayout& layout, PropertyValues& values, InspectorItemFlags flags)
    {
        InspectorEditState result;
        for (const auto& property : layout.GetProperties())
        {
            auto value = values.Get(property);
            const auto edit = DrawMaterialProperty(property, value, flags);

            // 打ち込みを確定した欄と、同時に触り始めた次の欄を混ぜないよう、変えた欄があればその状態だけを返す
            if (edit.changed)
            {
                values.Set(property, std::move(value));
                result = edit;
            }
            else if (!result.changed)
                result.active |= edit.active;
        }
        return result;
    }
}
