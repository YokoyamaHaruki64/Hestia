/*=============================================================================

 File   : SerializedValue.h
 Desc   : 保存フィールドと Script フィールドで共有する値の型を定義する。

------------------------------------------------------------------------------

 Date   : 2026/12/20
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _SERIALIZED_VALUE_H_
#define _SERIALIZED_VALUE_H_

#include <cstdint>
#include <string>
#include <variant>
#include <vector>

#include "Engine/Include/API/AssetTypes.h"

namespace Hestia
{
    struct SerializedField;

    /// @brief 保存・Inspector・DLL 境界で受け渡すフィールドの値
    struct SerializedValue
    {
        using Array = std::vector<SerializedValue>;
        using Map = std::vector<SerializedField>;       // 名前と値の組。並びは保存した順

        std::variant<bool, int64_t, uint64_t, double, std::string, Array, AssetGuid, Map> value;    // 空の AssetGuid は null 参照を表す
        bool operator==(const SerializedValue&) const;
    };

    struct SerializedField
    {
        std::string name;
        SerializedValue value;
        bool operator==(const SerializedField&) const = default;
    };

    inline bool SerializedValue::operator==(const SerializedValue&) const = default;
}

#endif // _SERIALIZED_VALUE_H_
