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
#include <typeindex>
#include <type_traits>
#include <utility>

#include "Utility/Include/Math/Quaternion.h"
#include "Utility/Include/Math/Vector2.h"
#include "Utility/Include/Math/Vector3.h"
#include "Utility/Include/Math/Vector4.h"
#include "Utility/Include/Color.h"
#include "Engine/Include/API/ScriptFieldValue.h"

namespace Hestia
{
    /// @brief Script の具象フィールド型から DLL 境界で使う表示種別を得る。
    template<class T>
    constexpr InspectorFieldKind InspectorFieldKindOf()
    {
        if constexpr (std::is_same_v<T, Vector2>) return InspectorFieldKind::Vector2;
        if constexpr (std::is_same_v<T, Vector3>) return InspectorFieldKind::Vector3;
        if constexpr (std::is_same_v<T, Vector4>) return InspectorFieldKind::Vector4;
        if constexpr (std::is_same_v<T, Quaternion>) return InspectorFieldKind::Quaternion;
        if constexpr (std::is_same_v<T, Color>) return InspectorFieldKind::Color;
        return InspectorFieldKind::Default;
    }

    namespace SerializeDetail
    {
        template<class T>
        inline constexpr bool IsVector = false;

        template<class Element, class Allocator>
        inline constexpr bool IsVector<std::vector<Element, Allocator>> = true;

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
                if (const auto* item = std::get_if<T>(&value.m_value))
                    return *item;
            }
            else if constexpr (std::is_integral_v<T>)
            {
                if (const auto* item = std::get_if<int64_t>(&value.m_value))
                {
                    if constexpr (std::is_signed_v<T>)
                    {
                        if (*item >= std::numeric_limits<T>::lowest() && *item <= std::numeric_limits<T>::max())
                            return static_cast<T>(*item);
                    }
                    else if (*item >= 0 && static_cast<uint64_t>(*item) <= std::numeric_limits<T>::max())
                        return static_cast<T>(*item);
                }
                if (const auto* item = std::get_if<uint64_t>(&value.m_value);
                    item && *item <= static_cast<uint64_t>(std::numeric_limits<T>::max()))
                    return static_cast<T>(*item);
            }
            else if constexpr (std::is_floating_point_v<T>)
            {
                if (const auto* item = std::get_if<double>(&value.m_value))
                {
                    if (*item == std::numeric_limits<double>::infinity() ||
                        *item == -std::numeric_limits<double>::infinity() || *item != *item ||
                        (*item >= std::numeric_limits<T>::lowest() && *item <= std::numeric_limits<T>::max()))
                        return static_cast<T>(*item);
                }
                if (const auto* item = std::get_if<int64_t>(&value.m_value))
                    return static_cast<T>(*item);
                if (const auto* item = std::get_if<uint64_t>(&value.m_value))
                    return static_cast<T>(*item);
            }
            else if constexpr (InspectorFieldKindOf<T>() != InspectorFieldKind::Default || IsVector<T>)
            {
                const auto* items = std::get_if<SerializedValue::Array>(&value.m_value);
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

    /// @brief 保存フィールドを Inspector でどう扱うかを指定する
    enum class InspectorFieldMode { ReadOnly, Editable, HideInspector };

    /// @brief 保存用の操作とは別に Inspector から使う Getter と Setter
    template<class Value>
    struct InspectorAccess
    {
        Value (*get)(EntityHandle) = nullptr;
        bool (*set)(EntityHandle, const Value&) = nullptr;
    };

    template<class Value>
    InspectorAccess(Value (*)(EntityHandle), bool (*)(EntityHandle, const Value&)) -> InspectorAccess<Value>;

    /// @brief 保存フィールドのキー・値型・読み書き操作と Inspector 設定
    /// @note 呼び出し中だけ、同じ生存Entityの登録済みComponentとHandleを借用する
    struct SerializeFieldDescriptor
    {
        using Reader = std::function<SerializedValue(const void*, EntityHandle)>;
        using Writer = std::function<bool(void*, EntityHandle, const SerializedValue&)>;

        std::string_view name;
        std::type_index valueType;
        Reader read;
        bool (*accepts)(const SerializedValue&);
        Writer write;
        InspectorFieldMode inspectorMode = InspectorFieldMode::ReadOnly;
        Reader inspectorRead{};
        Writer inspectorWrite{};
        AssetType assetType = AssetType::None;

        /// @brief Inspector の専用 Getter があれば、表示する値をそこから取得する
        SerializedValue ReadForInspector(const void* component, EntityHandle entity) const
        {
            return (inspectorRead ? inspectorRead : read)(component, entity);
        }

        /// @brief Inspector の専用 Setter があれば、入力値をそこへ渡す
        bool WriteForInspector(void* component, EntityHandle entity, const SerializedValue& value) const
        {
            return (inspectorWrite ? inspectorWrite : write)(component, entity, value);
        }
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
        constexpr auto operator()(std::string_view name, Value Component::* member,
            InspectorFieldMode mode = InspectorFieldMode::ReadOnly) const
        {
            return Append([name, member, mode]
            {
                return SerializeFieldDescriptor{
                    name, typeid(Value),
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
                    },
                    mode
                };
            });
        }

        /// @brief EntityHandleを取る既存のGetterとSetterを読み書きに使う
        template<class Value>
        constexpr auto operator()(std::string_view name, Value (*get)(EntityHandle),
            bool (*set)(EntityHandle, const Value&), InspectorFieldMode mode = InspectorFieldMode::ReadOnly,
            InspectorAccess<Value> inspector = {}, AssetType assetType = AssetType::None) const
        {
            return Append([name, get, set, mode, inspector, assetType]
            {
                // 保存と Inspector で同じ値変換を行い、アクセス先だけを切り替える
                auto field = SerializeFieldDescriptor{
                    name, typeid(Value), MakeReader(get),
                    [](const SerializedValue& value) { return SerializeDetail::FromSerializedValue<Value>(value).has_value(); },
                    MakeWriter(set), mode, {}, {}, assetType
                };
                if (inspector.get != nullptr && inspector.set != nullptr)
                {
                    field.inspectorRead = MakeReader(inspector.get);
                    field.inspectorWrite = MakeWriter(inspector.set);
                }
                return field;
            });
        }

        /// @brief 型付きAsset HandleをGUIDで保存し、InspectorへAsset種別を渡す
        template<class Component, class Asset, class Value>
        constexpr auto operator()(std::string_view name, AssetHandle<Asset> Component::*, Value (*get)(EntityHandle),
            bool (*set)(EntityHandle, const Value&)) const
        {
            return (*this)(name, get, set, InspectorFieldMode::Editable, {}, AssetTypeOf<Asset>());
        }

        /// @brief 型付き参照のメンバーから期待型を得て、保存・編集には GUID アクセスを使う。
        template<class Component, class Member, class Value>
        constexpr auto operator()(std::string_view name, Member Component::*, Value (*get)(EntityHandle),
            bool (*set)(EntityHandle, const Value&)) const
        {
            return Append([name, get, set]
            {
                constexpr auto assetType = []
                {
                    if constexpr (SerializeDetail::IsVector<Member>)
                        return AssetTypeOf<std::remove_pointer_t<typename Member::value_type>>();
                    else
                        return AssetTypeOf<std::remove_pointer_t<Member>>();
                }();
                static_assert(assetType != AssetType::None);
                return SerializeFieldDescriptor{
                    name, typeid(Value), MakeReader(get),
                    [](const SerializedValue& value) { return SerializeDetail::FromSerializedValue<Value>(value).has_value(); },
                    MakeWriter(set), InspectorFieldMode::Editable, {}, {}, assetType
                };
            });
        }

        /// @brief Inspector 専用の読み書きでフィールドの編集を許可する
        template<class Value>
        constexpr auto operator()(std::string_view name, Value (*get)(EntityHandle),
            bool (*set)(EntityHandle, const Value&), InspectorAccess<Value> inspector) const
        {
            return (*this)(name, get, set, InspectorFieldMode::Editable, inspector);
        }

    private:
        template<class Value>
        static auto MakeReader(Value (*get)(EntityHandle))
        {
            return [get](const void*, EntityHandle entity)
            {
                return SerializeDetail::ToSerializedValue(get(entity));
            };
        }

        template<class Value>
        static auto MakeWriter(bool (*set)(EntityHandle, const Value&))
        {
            return [set](void*, EntityHandle entity, const SerializedValue& value)
            {
                const auto typed = SerializeDetail::FromSerializedValue<Value>(value);
                return typed && set(entity, *typed);
            };
        }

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
