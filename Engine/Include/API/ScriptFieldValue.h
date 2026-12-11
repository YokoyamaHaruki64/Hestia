/*=============================================================================

 File   : ScriptFieldValue.h
 Desc   : Engine と Game が共有する Script フィールド値と表示設定。

=============================================================================*/

#ifndef _SCRIPT_FIELD_VALUE_H_
#define _SCRIPT_FIELD_VALUE_H_

#include <string_view>
#include <type_traits>

#include "Engine/Include/Serialize/SerializedEntity.h"

struct Vector2;
struct Vector3;
struct Vector4;
struct Quaternion;
struct Color;

namespace Hestia
{
    /// @brief 保存値から Inspector の入力形式を選ぶ。
    enum class InspectorFieldKind : std::uint8_t
    {
        Default = 0, Vector2 = 1, Vector3 = 2, Vector4 = 3, Quaternion = 4, Color = 5
    };

    /// @brief Script の具象フィールド型から DLL 境界で使う表示種別を得る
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

    /// @brief 保存フィールドの Inspector への公開範囲。
    enum class InspectorMode : std::uint8_t { Editable = 0, ReadOnly = 1, Hide = 2 };

    /// @brief SERIALIZE 属性から生成するフィールドの表示設定。
    struct InspectorFieldOptions
    {
        InspectorMode m_mode = InspectorMode::Editable;
    };

    /// @brief Script フィールドの名前、表示設定、現在値。名前は Game が所有する。
    struct ScriptFieldValue
    {
        std::string_view m_name;
        InspectorFieldKind m_kind = InspectorFieldKind::Default;
        InspectorFieldOptions m_options;
        SerializedValue m_value;
        AssetType m_assetType = AssetType::None;
    };
}

#endif // _SCRIPT_FIELD_VALUE_H_
