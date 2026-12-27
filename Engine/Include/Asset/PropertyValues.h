/*=============================================================================

 File   : PropertyValues.h
 Desc   : シェーダーの既定値から変えた値の入れ物を宣言する。

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _PROPERTY_VALUES_H_
#define _PROPERTY_VALUES_H_

#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "Engine/Include/API/MaterialPropertyValue.h"
#include "Engine/Include/API/SerializedValue.h"

namespace Hestia
{
    class PropertyLayout;
    struct MaterialPropertyDesc;
    struct PackedProperties;

    /// @brief シェーダーの既定値から変えた値だけを、Property の名前で持つ
    /// @note どの宣言に対する値かは持たない。宣言が変わって合わなくなった値は使わず、既定値になる
    class PropertyValues
    {
    public:
        struct Item
        {
            std::string name;
            MaterialPropertyValue value;
        };

        /// @brief 今の値。変えていなければ既定値
        const MaterialPropertyValue& Get(const MaterialPropertyDesc& property) const;

        /// @brief 値を変える。既定値と同じ値なら、変えていない状態に戻す
        /// @pre value の型は property の既定値と同じ
        /// @return 今の値と違っていた: true
        bool Set(const MaterialPropertyDesc& property, MaterialPropertyValue value);

        std::span<const Item> GetItems() const { return m_items; }

        /// @brief 既定値に変えた値を重ね、定数バッファの並びに詰める
        PackedProperties Pack(const PropertyLayout& layout) const;

        /// @brief 変えた値を保存形式にする。保存できない値（有限でない数値、ファイルのない Texture）は、ログを出して除く
        /// @param owner ログに出す持ち主の名前
        SerializedValue::Map Save(std::string_view owner) const;

        /// @brief 保存した値で置き換える。宣言にない名前、重なった名前、型の合わない値は、ログを出して既定値にする
        /// @param owner ログに出す持ち主の名前
        /// @return すべての値を使えた: true
        bool Load(const SerializedValue::Map& fields, const PropertyLayout& layout, std::string_view owner);

        bool operator==(const PropertyValues& other) const;

    private:
        std::vector<Item> m_items;
    };
}

#endif // _PROPERTY_VALUES_H_
