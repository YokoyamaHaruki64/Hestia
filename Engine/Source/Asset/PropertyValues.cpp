/*=============================================================================

 File   : PropertyValues.cpp
 Desc   : シェーダーの既定値から変えた値の、変更・保存・読み込みを実装する。

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Asset/PropertyValues.h"

#include "API/SerializeFields.h"
#include "Asset/AssetSystem.h"
#include "Asset/MaterialShader.h"
#include "Asset/PropertyLayout.h"
#include "Graphics/RenderSubmission.h"
#include "Log/Logger.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>

namespace Hestia
{
    namespace
    {
        // 同じ型で同じ値か。詰めた後の色が同じでも、色と段数の組が違えば別の値とする
        bool IsEqual(const MaterialPropertyValue& left, const MaterialPropertyValue& right)
        {
            return left.index() == right.index() && std::visit([&right]<class T>(const T& value)
            {
                static_assert(std::is_trivially_copyable_v<T>);
                return std::memcmp(&value, &std::get<T>(right), sizeof(T)) == 0;
            }, left);
        }

        // 数値がすべて有限か。配列は中まで確かめる
        bool IsFinite(const SerializedValue& value)
        {
            if (const auto* number = std::get_if<double>(&value.value))
                return std::isfinite(*number);
            const auto* items = std::get_if<SerializedValue::Array>(&value.value);
            return !items || std::ranges::all_of(*items, IsFinite);
        }

        // 値を保存形式へ変える。Texture は永続参照、ベクトルは配列、行列は行ごとの配列にする
        std::optional<SerializedValue> Encode(const MaterialPropertyValue& value)
        {
            return std::visit([]<class T>(const T& item) -> std::optional<SerializedValue>
            {
                SerializedValue result;
                if constexpr (std::is_same_v<T, AssetHandle<Texture>>)
                {
                    // 永続参照を持たない Texture は、保存しても読み戻せない
                    const auto guid = AssetSystem::GetReference(item);
                    if (item.IsValid() && !guid)
                        return std::nullopt;
                    result = { guid };
                }
                else if constexpr (requires { item.m; })
                {
                    SerializedValue::Array rows;
                    for (const auto& row : item.m)
                        rows.push_back(SerializeDetail::ToSerializedValue(std::vector(std::begin(row), std::end(row))));
                    result = { std::move(rows) };
                }
                else
                    result = SerializeDetail::ToSerializedValue(item);
                return IsFinite(result) ? std::optional(std::move(result)) : std::nullopt;
            }, value);
        }

        // 保存した値を、宣言した型で読み戻す
        std::optional<MaterialPropertyValue> Decode(const SerializedValue& value, const MaterialPropertyDesc& property)
        {
            if (!IsFinite(value))
                return std::nullopt;
            return std::visit([&]<class T>(const T&) -> std::optional<MaterialPropertyValue>
            {
                if constexpr (std::is_same_v<T, AssetHandle<Texture>>)
                {
                    // 空の参照は、Texture を選んでいないことを表す
                    const auto* guid = std::get_if<AssetGuid>(&value.value);
                    if (guid && !*guid)
                        return T{};
                    const auto texture = guid ? AssetSystem::Load<Texture>(*guid) : T{};
                    return texture.IsValid() ? std::optional<MaterialPropertyValue>(texture) : std::nullopt;
                }
                else if constexpr (requires(T matrix) { matrix.m; })
                {
                    T matrix;
                    const auto rows = SerializeDetail::FromSerializedValue<std::vector<std::vector<float>>>(value);
                    if (!rows || rows->size() != std::size(matrix.m))
                        return std::nullopt;
                    for (std::size_t index = 0; index < rows->size(); ++index)
                    {
                        const auto& row = (*rows)[index];
                        if (row.size() != std::size(matrix.m[index]))
                            return std::nullopt;
                        std::ranges::copy(row, matrix.m[index]);
                    }
                    return matrix;
                }
                else
                    return SerializeDetail::FromSerializedValue<T>(value);
            }, property.defaultValue);
        }
    }

    const MaterialPropertyValue& PropertyValues::Get(const MaterialPropertyDesc& property) const
    {
        const auto found = std::ranges::find(m_items, property.name, &Item::name);
        return found != m_items.end() && found->value.index() == property.defaultValue.index() ? found->value : property.defaultValue;
    }

    bool PropertyValues::Set(const MaterialPropertyDesc& property, MaterialPropertyValue value)
    {
        if (IsEqual(value, Get(property)))
            return false;

        const auto found = std::ranges::find(m_items, property.name, &Item::name);
        if (IsEqual(value, property.defaultValue))
            m_items.erase(found);
        else if (found != m_items.end())
            found->value = std::move(value);
        else
            m_items.push_back({ property.name, std::move(value) });
        return true;
    }

    PackedProperties PropertyValues::Pack(const PropertyLayout& layout) const
    {
        PackedProperties result;
        result.constants.resize(layout.GetConstantBufferSize());
        for (const auto& property : layout.GetProperties())
        {
            // シェーダーが使っていない Property は、定数バッファに場所がない
            if (property.offset == UINT32_MAX)
                continue;

            // Texture の番号はレンダー側が書く。float3x3 だけは、行ごとに 16 バイト境界へ揃える
            const auto& value = Get(property);
            auto* out = result.constants.data() + property.offset;
            if (const auto* texture = std::get_if<AssetHandle<Texture>>(&value))
                result.textures.push_back({ property.offset, *texture, property.blackFallback });
            else if (const auto* matrix = std::get_if<Matrix3x3>(&value))
            {
                for (std::size_t row = 0; row < 3; ++row)
                    std::memcpy(out + row * 16, matrix->m[row], sizeof(matrix->m[row]));
            }
            else
                WriteInstanceField(out, value);
        }
        return result;
    }

    SerializedValue::Map PropertyValues::Save(std::string_view owner) const
    {
        SerializedValue::Map fields;
        for (const auto& item : m_items)
        {
            if (auto value = Encode(item.value))
                fields.push_back({ item.name, std::move(*value) });
            else
                Logger::Error(std::string(owner) + ": could not save the Property '" + item.name + "'");
        }
        return fields;
    }

    bool PropertyValues::Load(const SerializedValue::Map& fields, const PropertyLayout& layout, std::string_view owner)
    {
        m_items.clear();
        std::vector<std::string_view> loaded;
        for (const auto& [name, stored] : fields)
        {
            const auto* property = std::ranges::contains(loaded, name) ? nullptr : layout.Find(name);
            auto value = property ? Decode(stored, *property) : std::nullopt;
            if (!value)
            {
                Logger::Error(std::string(owner) + ": unknown, duplicate or invalid Property '" + name + "'");
                continue;
            }
            loaded.push_back(name);
            Set(*property, std::move(*value));
        }
        return loaded.size() == fields.size();
    }

    bool PropertyValues::operator==(const PropertyValues& other) const
    {
        return std::ranges::equal(m_items, other.m_items, [](const Item& left, const Item& right)
        {
            return left.name == right.name && IsEqual(left.value, right.value);
        });
    }
}
