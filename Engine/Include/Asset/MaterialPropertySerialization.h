/*=============================================================================

 File   : MaterialPropertySerialization.h
 Desc   : Property の値と保存形式の変換を宣言する。

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _MATERIAL_PROPERTY_SERIALIZATION_H_
#define _MATERIAL_PROPERTY_SERIALIZATION_H_

#include "API/SerializedValue.h"
#include "Asset/MaterialProperty.h"

#include <optional>

namespace Hestia
{
    /// @brief Property の値を保存形式へ変換する。Texture は永続参照、ベクトルと行列は配列にする
    /// @return 有限でない数値か、永続参照を持たない Texture: nullopt
    std::optional<SerializedValue> EncodeProperty(const MaterialPropertyValue& value);

    /// @brief 保存値を Property の宣言の型で解釈して値へ戻す。Texture は読み込む
    /// @return 型か要素数が宣言と合わない: nullopt
    std::optional<MaterialPropertyValue> DecodeProperty(const SerializedValue& value, const MaterialPropertyDesc& property);
}

#endif // _MATERIAL_PROPERTY_SERIALIZATION_H_
