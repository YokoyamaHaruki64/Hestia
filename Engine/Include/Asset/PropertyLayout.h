/*=============================================================================

 File   : PropertyLayout.h
 Desc   : シェーダーの Properties の宣言と、定数バッファの配置を表す型を宣言する。

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _PROPERTY_LAYOUT_H_
#define _PROPERTY_LAYOUT_H_

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "Asset/MaterialProperty.h"

struct ID3D12ShaderReflection;

namespace Hestia
{
    struct PackedProperties;

    /// @brief Properties を置く定数バッファの、HLSL での名前と b 番号
    struct PropertyBuffer
    {
        std::string_view name;
        std::uint32_t slot;
    };

    /// @brief 値の型に対応する、定数バッファの中での HLSL の型名。Texture は SRV インデックスの uint
    std::string_view GetHlslType(const MaterialPropertyValue& value);

    /// @brief .matsh・.scrsh・.litsh の Properties の宣言と、定数バッファの中の配置
    class PropertyLayout
    {
    public:
        PropertyLayout() = default;

        /// @brief 宣言から作る。配置は、コンパイルした Stage を Merge するたびに決まっていく
        /// @param constantBufferSize 配置済みの宣言を渡すときの、定数バッファのバイト数
        explicit PropertyLayout(std::vector<MaterialPropertyDesc> properties, std::uint32_t constantBufferSize = 0);

        /// @brief 定数バッファの宣言と、Texture を名前で読むためのマクロを作る
        std::string GenerateHlsl(const PropertyBuffer& buffer) const;

        /// @brief GenerateHlsl の宣言を入れてコンパイルした Stage から、使う Property の配置を記録する
        /// @return 利用者の定数バッファが、使えない番号を使っている: false
        bool Merge(ID3D12ShaderReflection& reflection, const PropertyBuffer& buffer, std::string& error);

        /// @brief 値を定数バッファの並びに詰める
        /// @param values 宣言の順。型は既定値と同じ
        PackedProperties Pack(std::span<const MaterialPropertyValue> values) const;

        /// @return 宣言されていない: nullptr
        const MaterialPropertyDesc* Find(MaterialPropertyID id) const;
        const MaterialPropertyDesc* Find(std::string_view name) const;

        /// @brief 宣言の順の一覧
        std::span<const MaterialPropertyDesc> GetProperties() const { return m_properties; }
        std::uint32_t GetConstantBufferSize() const { return m_constantBufferSize; }

    private:
        std::vector<MaterialPropertyDesc> m_properties;
        std::unordered_map<MaterialPropertyID, std::size_t> m_indices;  // m_properties の添字
        std::uint32_t m_constantBufferSize = 0;
    };
}

#endif // _PROPERTY_LAYOUT_H_
