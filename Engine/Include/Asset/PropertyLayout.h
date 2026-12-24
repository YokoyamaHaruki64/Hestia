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
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "Asset/MaterialProperty.h"

struct ID3D12ShaderReflection;

namespace Hestia
{
    /// @brief Properties を置く定数バッファの、HLSL での名前と b 番号
    struct PropertyBuffer
    {
        std::string_view name;
        std::uint32_t slot;
    };

    /// @brief 値の型に対応する、定数バッファの中での HLSL の型名。Texture は SRV インデックスの uint
    std::string_view GetHlslType(const MaterialPropertyValue& value);

    /// @brief 値を HLSL の定数バッファの並びで書く。Texture は何も書かない
    /// @pre constants は、property の配置を決めた PropertyLayout の大きさを持つ
    void WriteConstant(std::span<std::byte> constants, const MaterialPropertyDesc& property, const MaterialPropertyValue& value);

    /// @brief .matsh・.scrsh・.litsh の Properties の宣言と、定数バッファの中の配置
    class PropertyLayout
    {
    public:
        PropertyLayout() = default;

        /// @brief 宣言から作る。配置は、コンパイルした Stage を Merge するたびに決まっていく
        /// @param constantBufferSize 配置済みの宣言を渡すときの、定数バッファのバイト数
        /// @return 名前が空か重なる場合と、配置が範囲の外か重なる場合: nullopt。理由はログに出る
        static std::optional<PropertyLayout> Create(std::vector<MaterialPropertyDesc> properties,
            std::uint32_t constantBufferSize = 0);

        /// @brief 定数バッファの宣言と、Texture を名前で読むためのマクロを作る
        std::string GenerateHlsl(const PropertyBuffer& buffer) const;

        /// @brief Stage が使う Property の配置を記録する。ほかの Stage で決まった配置とは一致しなければならない
        bool Merge(ID3D12ShaderReflection& reflection, const PropertyBuffer& buffer, std::string& error);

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
