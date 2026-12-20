/*=============================================================================

 File   : SerializeFields.h
 Desc   : Componentの保存フィールド宣言を型ごとの読み書き操作に変換する。

------------------------------------------------------------------------------

 Date   : 2026/11/19
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _SERIALIZE_FIELDS_H_
#define _SERIALIZE_FIELDS_H_

#include <functional>
#include <limits>
#include <optional>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

#include "Utility/Include/Math/Quaternion.h"
#include "Utility/Include/Math/Vector2.h"
#include "Utility/Include/Math/Vector3.h"
#include "Utility/Include/Math/Vector4.h"
#include "Utility/Include/Color.h"
#include "Engine/Include/API/EntityHandle.h"
#include "Engine/Include/API/SerializedValue.h"

namespace Hestia
{
    namespace SerializeDetail
    {
        // std::vector を要素ごとの配列として扱うための判定
        template<class T>
        inline constexpr bool IsVector = false;

        template<class Element, class Allocator>
        inline constexpr bool IsVector<std::vector<Element, Allocator>> = true;

        // Registry が宣言した C++ 型の値を、YAML と共有する保存値へ変換する
        template<class T>
        SerializedValue ToSerializedValue(const T& value)
        {
            using Value = std::remove_cvref_t<T>;

            // スカラーは型を保ったまま、整数と浮動小数の幅を揃える
            if constexpr (
                std::is_same_v<Value, bool> ||
                std::is_same_v<Value, std::string> ||
                std::is_same_v<Value, AssetGuid>)
                return { value };

            else if constexpr (std::is_integral_v<Value> && sizeof(Value) <= sizeof(uint64_t))
            {
                using Integer = std::conditional_t<std::is_signed_v<Value>, int64_t, uint64_t>;
                return { static_cast<Integer>(value) };
            }
            else if constexpr (std::is_same_v<Value, float> || std::is_same_v<Value, double>)
                return { static_cast<double>(value) };

            // 数学型の成分順を固定し、vectorの要素は同じ変換に戻す
            else if constexpr (std::is_same_v<Value, Vector2>)
                return { SerializedValue::Array{ {double{value.x}}, {double{value.y}} } };

            else if constexpr (std::is_same_v<Value, Vector3>)
                return { SerializedValue::Array{ {double{value.x}}, {double{value.y}}, {double{value.z}} } };

            else if constexpr (std::is_same_v<Value, Vector4> || std::is_same_v<Value, Quaternion>)
                return { SerializedValue::Array{
                    {double{value.x}}, {double{value.y}}, {double{value.z}}, {double{value.w}} } };

            else if constexpr (std::is_same_v<Value, Color>)
                return { SerializedValue::Array{
                    {double{value.r}}, {double{value.g}}, {double{value.b}}, {double{value.a}} } };

            else if constexpr (IsVector<Value>)
            {
                using Element = typename Value::value_type;
                SerializedValue::Array items;
                items.reserve(value.size());
                for (const Element& item : value)
                    items.push_back(ToSerializedValue(item));

                return { std::move(items) };
            }
            else
                static_assert(!std::is_same_v<Value, Value>, "Unsupported serialize field type");
        }

        // YAMLとモデルから得た同じ保存値を、Registryが宣言したC++型へ戻す
        template<class T>
        std::optional<T> FromSerializedValue(const SerializedValue& value)
        {
            if constexpr (
                std::is_same_v<T, bool> ||
                std::is_same_v<T, std::string> ||
                std::is_same_v<T, AssetGuid>)
            {
                if (const auto* item = std::get_if<T>(&value.value))
                    return *item;
            }
            else if constexpr (std::is_integral_v<T>)
            {
                // 符号付き・符号なしのどちらで保存されていても、T の範囲内なら受け付ける
                if (const auto* item = std::get_if<int64_t>(&value.value))
                {
                    if constexpr (std::is_signed_v<T>)
                    {
                        if (*item >= std::numeric_limits<T>::lowest() && *item <= std::numeric_limits<T>::max())
                            return static_cast<T>(*item);
                    }
                    else if (*item >= 0 && static_cast<uint64_t>(*item) <= std::numeric_limits<T>::max())
                        return static_cast<T>(*item);
                }
                if (const auto* item = std::get_if<uint64_t>(&value.value);
                    item && *item <= static_cast<uint64_t>(std::numeric_limits<T>::max()))
                    return static_cast<T>(*item);
            }
            else if constexpr (std::is_floating_point_v<T>)
            {
                // 無限大と NaN はそのまま通し、有限値は T の範囲内だけ受け付ける。整数表記も許す
                if (const auto* item = std::get_if<double>(&value.value))
                {
                    if (*item == std::numeric_limits<double>::infinity() ||
                        *item == -std::numeric_limits<double>::infinity() || *item != *item ||
                        (*item >= std::numeric_limits<T>::lowest() && *item <= std::numeric_limits<T>::max()))
                        return static_cast<T>(*item);
                }
                if (const auto* item = std::get_if<int64_t>(&value.value))
                    return static_cast<T>(*item);
                if (const auto* item = std::get_if<uint64_t>(&value.value))
                    return static_cast<T>(*item);
            }
            else if constexpr (IsVector<T> || std::is_same_v<T, Vector2> || std::is_same_v<T, Vector3> ||
                std::is_same_v<T, Vector4> || std::is_same_v<T, Quaternion> || std::is_same_v<T, Color>)
            {
                const auto* items = std::get_if<SerializedValue::Array>(&value.value);
                if (!items)
                    return std::nullopt;

                if constexpr (IsVector<T>)
                {
                    T result;
                    result.reserve(items->size());
                    for (const auto& item : *items)
                    {
                        auto decoded = FromSerializedValue<typename T::value_type>(item);
                        if (!decoded)
                            return std::nullopt;
                        result.push_back(std::move(*decoded));
                    }
                    return result;
                }
                else
                {
                    constexpr size_t count = std::is_same_v<T, Vector2> ? 2 : std::is_same_v<T, Vector3> ? 3 : 4;
                    if (items->size() != count)
                        return std::nullopt;
                    float values[count];
                    for (size_t i = 0; i < count; ++i)
                    {
                        const auto decoded = FromSerializedValue<float>((*items)[i]);
                        if (!decoded)
                            return std::nullopt;
                        values[i] = *decoded;
                    }
                    if constexpr (count == 2)
                        return T(values[0], values[1]);
                    else if constexpr (count == 3)
                        return T(values[0], values[1], values[2]);
                    else
                        return T(values[0], values[1], values[2], values[3]);
                }
            }
            return std::nullopt;
        }
    }

    /// @brief 保存フィールドのキーと保存・復元の操作
    /// @note 呼び出し中だけ、同じ生存Entityの登録済みComponentとHandleを借用する
    struct SerializeFieldDescriptor
    {
        using Reader = std::function<SerializedValue(const void*, EntityHandle)>;
        using Writer = std::function<bool(void*, EntityHandle, const SerializedValue&)>;

        std::string_view name;
        Reader read;
        bool (*accepts)(const SerializedValue&);    // 書き込まずに値を型へ変換できるかだけを判定する
        Writer write;
    };

    /// @brief SerializeFieldDescriptorを1個作るラムダをフィールドごとに保持する
    /// @note Fields...は各ラムダの型の並び。異なる型も同じtupleに格納できる
    template<class... Fields>
    class SerializeFieldList
    {
    public:
        std::tuple<Fields...> fields;

        /// @brief メンバポインタから読み書き操作を作る
        template<class Component, class Value>
        constexpr auto operator()(std::string_view name, Value Component::* member) const
        {
            return Append([name, member]
            {
                return SerializeFieldDescriptor{
                    name,
                    [member](const void* component, EntityHandle)
                    {
                        return SerializeDetail::ToSerializedValue(static_cast<const Component*>(component)->*member);
                    },
                    [](const SerializedValue& value) { return SerializeDetail::FromSerializedValue<Value>(value).has_value(); },
                    [member](void* component, EntityHandle, const SerializedValue& value)
                    {
                        auto typed = SerializeDetail::FromSerializedValue<Value>(value);
                        if (!typed)
                            return false;

                        static_cast<Component*>(component)->*member = std::move(*typed);
                        return true;
                    }
                };
            });
        }

        /// @brief EntityHandleを取る既存のGetterとSetterを読み書きに使う
        template<class Value>
        constexpr auto operator()(std::string_view name, Value (*get)(EntityHandle),
            bool (*set)(EntityHandle, const Value&)) const
        {
            return Append([name, get, set]
            {
                return SerializeFieldDescriptor{
                    name, MakeReader(get),
                    [](const SerializedValue& value) { return SerializeDetail::FromSerializedValue<Value>(value).has_value(); },
                    MakeWriter(set)
                };
            });
        }

    private:
        // Getter の戻り値を保存値へ変換する Reader を作る
        template<class Value>
        static auto MakeReader(Value (*get)(EntityHandle))
        {
            return [get](const void*, EntityHandle entity)
            {
                return SerializeDetail::ToSerializedValue(get(entity));
            };
        }

        // 保存値を型変換してから Setter へ渡す Writer を作る
        template<class Value>
        static auto MakeWriter(bool (*set)(EntityHandle, const Value&))
        {
            return [set](void*, EntityHandle entity, const SerializedValue& value)
            {
                const auto typed = SerializeDetail::FromSerializedValue<Value>(value);
                return typed && set(entity, *typed);
            };
        }

        // Descriptor を作るラムダを 1 個追加したリストを返す
        template<class Field>
        constexpr auto Append(Field field) const
        {
            // 既存のラムダと今回のラムダを連結し、1項目増えた型のリストを返す
            // 次のoperator()はこの戻り値を使ってさらに1項目を追加する
            return SerializeFieldList<Fields..., Field>{ std::tuple_cat(fields, std::tuple{ field }) };
        }
    };
}

// 各 (キー, ...) は直前の戻り値に対するoperator()呼び出しになる
// 例: SerializeFieldList<>{}("a", &T::a)("b", &T::b)
#define SERIALIZE_FIELDS(...) \
    static constexpr auto SerializeFields() { return ::Hestia::SerializeFieldList<>{} __VA_ARGS__; }

#endif // _SERIALIZE_FIELDS_H_
