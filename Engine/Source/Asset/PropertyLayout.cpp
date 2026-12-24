/*=============================================================================

 File   : PropertyLayout.cpp
 Desc   : シェーダーの Properties の宣言から、HLSL の生成と配置の記録を行う。

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Asset/PropertyLayout.h"

#include <d3d12shader.h>

#include "Asset/Material.h"
#include "Graphics/DX12Support.h"
#include "Log/Logger.h"

#include <algorithm>
#include <cstring>
#include <type_traits>

namespace Hestia
{
    namespace
    {
        constexpr std::string_view TEXTURE_INDEX_PREFIX = "__hestia_srv_";     // Texture の SRV インデックスの変数名に付ける
        constexpr std::size_t REGISTER_SIZE = 16;

        bool IsTexture(const MaterialPropertyDesc& property)
        {
            return std::holds_alternative<AssetHandle<Texture>>(property.defaultValue);
        }

        // 定数バッファに置いたときのバイト数。float3x3 は行ごとに 16 バイト境界へ揃い、最後の行だけ詰める
        std::size_t GetConstantSize(const MaterialPropertyValue& value)
        {
            return std::visit([]<class T>(const T&) -> std::size_t
            {
                if constexpr (std::is_same_v<T, bool> || std::is_same_v<T, AssetHandle<Texture>>)
                    return sizeof(std::uint32_t);
                else if constexpr (std::is_same_v<T, HDRColor>)
                    return sizeof(Color);
                else if constexpr (std::is_same_v<T, Matrix3x3>)
                    return REGISTER_SIZE * 2 + sizeof(float) * 3;
                else
                    return sizeof(T);
            }, value);
        }

        // 値の型の大きさが足り、定数バッファに収まるか確かめる
        bool IsValidPlacement(const MaterialPropertyDesc& property, std::uint32_t constantBufferSize)
        {
            const auto required = GetConstantSize(property.defaultValue);
            return (IsTexture(property) ? property.size == required && property.offset % required == 0 : property.size >= required) &&
                property.offset <= constantBufferSize && property.size <= constantBufferSize - property.offset;
        }
    }

    std::string_view GetHlslType(const MaterialPropertyValue& value)
    {
        return std::visit([]<class T>(const T&) -> std::string_view
        {
            if constexpr (std::is_same_v<T, bool>)
                return "bool";
            else if constexpr (std::is_same_v<T, std::int32_t>)
                return "int";
            else if constexpr (std::is_same_v<T, float>)
                return "float";
            else if constexpr (std::is_same_v<T, Vector2>)
                return "float2";
            else if constexpr (std::is_same_v<T, Vector3>)
                return "float3";
            else if constexpr (std::is_same_v<T, Matrix3x3>)
                return "float3x3";
            else if constexpr (std::is_same_v<T, Matrix4x4>)
                return "float4x4";
            else if constexpr (std::is_same_v<T, AssetHandle<Texture>>)
                return "uint";
            else
                return "float4";
        }, value);
    }

    void WriteConstant(std::span<std::byte> constants, const MaterialPropertyDesc& property, const MaterialPropertyValue& value)
    {
        // どの Stage も使わない Property は、書く場所を持たない
        if (property.offset == UINT32_MAX)
            return;

        auto* out = constants.data() + property.offset;
        std::visit([&]<class T>(const T& item)
        {
            if constexpr (std::is_same_v<T, bool>)
            {
                const std::uint32_t flag = item ? 1u : 0u;
                std::memcpy(out, &flag, sizeof(flag));
            }
            else if constexpr (std::is_same_v<T, HDRColor>)
            {
                // シェーダーへは段数を掛けた後の色だけを渡す
                const Color scaled = item.GetScaled();
                std::memcpy(out, &scaled, sizeof(scaled));
            }
            else if constexpr (std::is_same_v<T, Matrix3x3>)
            {
                const auto matrix = property.rowMajor ? item : item.Transpose();
                for (std::size_t row = 0; row < 3; ++row)
                    std::memcpy(out + row * REGISTER_SIZE, matrix.m[row], sizeof(matrix.m[row]));
            }
            else if constexpr (std::is_same_v<T, Matrix4x4>)
            {
                const auto matrix = property.rowMajor ? item : item.Transpose();
                std::memcpy(out, &matrix, sizeof(matrix));
            }
            else if constexpr (!std::is_same_v<T, AssetHandle<Texture>>)
                std::memcpy(out, &item, sizeof(item));
        }, value);
    }

    std::optional<PropertyLayout> PropertyLayout::Create(std::vector<MaterialPropertyDesc> properties,
        std::uint32_t constantBufferSize)
    {
        PropertyLayout layout;
        std::vector<std::pair<std::uint32_t, std::uint32_t>> ranges;
        for (std::size_t index = 0; index < properties.size(); ++index)
        {
            const auto& property = properties[index];
            if (property.name.empty() || !layout.m_indices.emplace(Material::MakePropertyID(property.name), index).second)
            {
                Logger::Error("Properties have an empty, duplicate, or colliding name '" + property.name + "'");
                return std::nullopt;
            }
            if (property.offset == UINT32_MAX)
                continue;
            if (!IsValidPlacement(property, constantBufferSize))
            {
                Logger::Error("Property '" + property.name + "' does not fit in the constant buffer");
                return std::nullopt;
            }
            ranges.emplace_back(property.offset, property.offset + property.size);
        }

        // 隣り合う範囲が重なると、ほかの Property の値を壊す
        std::ranges::sort(ranges);
        for (std::size_t index = 1; index < ranges.size(); ++index)
        {
            if (ranges[index].first < ranges[index - 1].second)
            {
                Logger::Error("Properties overlap in the constant buffer");
                return std::nullopt;
            }
        }

        layout.m_properties = std::move(properties);
        layout.m_constantBufferSize = constantBufferSize;
        return layout;
    }

    std::string PropertyLayout::GenerateHlsl(const PropertyBuffer& buffer) const
    {
        if (m_properties.empty())
            return {};

        // マクロに直接 ResourceDescriptorHeap を書くと、DXC 1.9 では型が決まらない場所があるので、関数を通す
        std::string source = "#ifndef _HESTIA_PROPERTY_TEXTURE\n#define _HESTIA_PROPERTY_TEXTURE\n"
            "Texture2D _HestiaGetTexture2D(uint index) { return ResourceDescriptorHeap[index]; }\n#endif\n"
            "cbuffer " + std::string(buffer.name) + " : register(b" + std::to_string(buffer.slot) + ")\n{\n";
        std::string macros;
        for (const auto& property : m_properties)
        {
            const auto variable = (IsTexture(property) ? std::string(TEXTURE_INDEX_PREFIX) : std::string{}) + property.name;
            source += "    " + std::string(GetHlslType(property.defaultValue)) + " " + variable + ";\n";
            if (IsTexture(property))
                macros += "#define " + property.name + " _HestiaGetTexture2D(" + variable + ")\n";
        }
        return source + "};\n" + macros;
    }

    bool PropertyLayout::Merge(ID3D12ShaderReflection& reflection, const PropertyBuffer& buffer, std::string& error)
    {
        // Properties の番号と、Root Signature にない番号を、シェーダーが自分の定数バッファに使っていないか確かめる
        const std::string bufferName(buffer.name);
        D3D12_SHADER_DESC shaderDesc{};
        CheckDX12Result(reflection.GetDesc(&shaderDesc), "Failed to reflect a shader.");
        bool used = false;
        for (UINT index = 0; index < shaderDesc.BoundResources; ++index)
        {
            D3D12_SHADER_INPUT_BIND_DESC binding{};
            CheckDX12Result(reflection.GetResourceBindingDesc(index, &binding), "Failed to reflect a shader binding.");
            if (binding.Type != D3D_SIT_CBUFFER || binding.Space != 0)
                continue;
            const bool isProperties = bufferName == binding.Name;
            used |= isProperties;
            if (binding.BindPoint == 4 || isProperties != (binding.BindPoint == buffer.slot))
            {
                error = "constant buffer '" + std::string(binding.Name) + "' cannot use register b" + std::to_string(binding.BindPoint);
                return false;
            }
        }
        if (!used)
            return true;

        auto* constants = reflection.GetConstantBufferByName(bufferName.c_str());
        D3D12_SHADER_BUFFER_DESC bufferDesc{};
        CheckDX12Result(constants->GetDesc(&bufferDesc), "Failed to reflect " + bufferName + ".");
        m_constantBufferSize = std::max(m_constantBufferSize, bufferDesc.Size);

        for (UINT index = 0; index < bufferDesc.Variables; ++index)
        {
            auto* variable = constants->GetVariableByIndex(index);
            D3D12_SHADER_VARIABLE_DESC variableDesc{};
            D3D12_SHADER_TYPE_DESC type{};
            CheckDX12Result(variable->GetDesc(&variableDesc), "Failed to reflect a variable of " + bufferName + ".");
            CheckDX12Result(variable->GetType()->GetDesc(&type), "Failed to reflect a variable type of " + bufferName + ".");
            if ((variableDesc.uFlags & D3D_SVF_USED) == 0)
                continue;

            // Texture は SRV インデックスの変数名から Property の名前へ戻す
            std::string_view name(variableDesc.Name);
            if (name.starts_with(TEXTURE_INDEX_PREFIX))
                name.remove_prefix(TEXTURE_INDEX_PREFIX.size());
            const auto found = m_indices.find(Material::MakePropertyID(name));
            if (found == m_indices.end())
            {
                error = "'" + std::string(name) + "' is not declared in Properties";
                return false;
            }
            auto& property = m_properties[found->second];

            const bool rowMajor = type.Class == D3D_SVC_MATRIX_ROWS;
            const bool placed = property.offset != UINT32_MAX;
            if (placed && (property.offset != variableDesc.StartOffset || property.size != variableDesc.Size ||
                property.rowMajor != rowMajor))
            {
                error = "Property '" + property.name + "' has a different layout in another shader stage";
                return false;
            }
            property.offset = variableDesc.StartOffset;
            property.size = variableDesc.Size;
            property.rowMajor = rowMajor;
            if (!IsValidPlacement(property, m_constantBufferSize))
            {
                error = "Property '" + property.name + "' does not fit in the constant buffer";
                return false;
            }
        }
        return true;
    }

    const MaterialPropertyDesc* PropertyLayout::Find(MaterialPropertyID id) const
    {
        const auto found = m_indices.find(id);
        return found == m_indices.end() ? nullptr : &m_properties[found->second];
    }

    const MaterialPropertyDesc* PropertyLayout::Find(std::string_view name) const
    {
        const auto* property = Find(Material::MakePropertyID(name));
        return property && property->name == name ? property : nullptr;
    }
}
