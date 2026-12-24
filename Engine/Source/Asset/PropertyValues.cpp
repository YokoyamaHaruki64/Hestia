/*=============================================================================

 File   : PropertyValues.cpp
 Desc   : シェーダーの既定値から変えた値の、変更・保存・読み込みを実装する。

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Asset/PropertyValues.h"

#include "Asset/Material.h"
#include "Asset/MaterialPropertySerialization.h"
#include "Asset/PropertyLayout.h"
#include "Graphics/RenderSubmission.h"

#include <algorithm>

namespace Hestia
{
    const MaterialPropertyValue& PropertyValues::Get(const MaterialPropertyDesc& property) const
    {
        const auto found = std::ranges::find(m_items, property.name, &Item::name);
        return found != m_items.end() && found->value.index() == property.defaultValue.index() ? found->value : property.defaultValue;
    }

    void PropertyValues::Set(const MaterialPropertyDesc& property, MaterialPropertyValue value)
    {
        const auto found = std::ranges::find(m_items, property.name, &Item::name);
        if (Material::PropertyValuesEqual(value, property.defaultValue))
        {
            if (found != m_items.end())
                m_items.erase(found);
        }
        else if (found != m_items.end())
            found->value = std::move(value);
        else
            m_items.push_back({ property.name, std::move(value) });
    }

    SerializedValue::Map PropertyValues::Save(std::vector<std::string>& failed) const
    {
        SerializedValue::Map fields;
        for (const auto& item : m_items)
        {
            if (auto value = EncodeProperty(item.value))
                fields.push_back({ item.name, std::move(*value) });
            else
                failed.push_back(item.name);
        }
        return fields;
    }

    void PropertyValues::Load(const SerializedValue::Map& fields, const PropertyLayout& layout, std::vector<std::string>& failed)
    {
        m_items.clear();
        std::vector<std::string_view> loaded;
        for (const auto& [name, stored] : fields)
        {
            const auto* property = std::ranges::contains(loaded, name) ? nullptr : layout.Find(name);
            auto value = property ? DecodeProperty(stored, *property) : std::nullopt;
            if (!value)
            {
                failed.push_back(name);
                continue;
            }
            loaded.push_back(name);
            Set(*property, std::move(*value));
        }
    }
}
