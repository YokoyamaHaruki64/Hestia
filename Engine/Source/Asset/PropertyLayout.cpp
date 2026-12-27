/*=============================================================================

 File   : PropertyLayout.cpp
 Desc   : シェーダーの Properties の宣言から、HLSL の生成・配置の記録・値の詰め込みを行う。

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Asset/PropertyLayout.h"

#include <d3d12shader.h>

#include "Asset/Material.h"
#include "Asset/MaterialShader.h"
#include "Graphics/DX12Support.h"
#include "Graphics/RenderSubmission.h"

#include <cstring>

namespace Hestia
{
    std::string_view GetHlslType(const MaterialPropertyValue& value)
    {
        // MaterialPropertyValue に並べた型の順
        static constexpr std::string_view NAMES[] = { "bool", "int", "float", "float2", "float3", "float4", "float4", "float4",
            "float3x3", "float4x4", "uint" };
        static_assert(std::size(NAMES) == std::variant_size_v<MaterialPropertyValue>);
        return NAMES[value.index()];
    }

    PropertyLayout::PropertyLayout(std::vector<MaterialPropertyDesc> properties, std::uint32_t constantBufferSize)
        : m_properties(std::move(properties)), m_constantBufferSize(constantBufferSize)
    {
        for (std::size_t index = 0; index < m_properties.size(); ++index)
            m_indices.emplace(Material::MakePropertyID(m_properties[index].name), index);
    }

    std::string PropertyLayout::GenerateHlsl(const PropertyBuffer& buffer) const
    {
        if (m_properties.empty())
            return {};

        // Texture は SRV インデックスを持ち、名前で読むマクロを通して使う。
        // マクロに直接 ResourceDescriptorHeap を書くと、DXC 1.9 では型が決まらない場所があるので、関数を通す
        std::string source = "#ifndef _HESTIA_PROPERTY_TEXTURE\n#define _HESTIA_PROPERTY_TEXTURE\n"
            "Texture2D _HestiaGetTexture2D(uint index) { return ResourceDescriptorHeap[index]; }\n#endif\n"
            "cbuffer " + std::string(buffer.name) + " : register(b" + std::to_string(buffer.slot) + ")\n{\n";
        std::string macros;
        for (const auto& property : m_properties)
        {
            const bool texture = std::holds_alternative<AssetHandle<Texture>>(property.defaultValue);
            const auto variable = (texture ? "__hestia_srv_" : "") + property.name;
            source += "    " + std::string(GetHlslType(property.defaultValue)) + " " + variable + ";\n";
            if (texture)
                macros += "#define " + property.name + " _HestiaGetTexture2D(" + variable + ")\n";
        }
        return source + "};\n" + macros;
    }

    bool PropertyLayout::Merge(ID3D12ShaderReflection& reflection, const PropertyBuffer& buffer, std::string& error)
    {
        // Properties の番号と、Root Signature から廃止した b4 は、利用者の定数バッファに使えない
        D3D12_SHADER_DESC shader{};
        CheckDX12Result(reflection.GetDesc(&shader), "Failed to reflect a shader.");
        bool used = false;
        for (UINT index = 0; index < shader.BoundResources; ++index)
        {
            D3D12_SHADER_INPUT_BIND_DESC binding{};
            CheckDX12Result(reflection.GetResourceBindingDesc(index, &binding), "Failed to reflect a shader binding.");
            if (binding.Type != D3D_SIT_CBUFFER || binding.Space != 0)
                continue;
            const bool isProperties = !m_properties.empty() && buffer.name == binding.Name;
            used |= isProperties;
            if (binding.BindPoint == 4 || (binding.BindPoint == buffer.slot && !isProperties))
            {
                error = "constant buffer '" + std::string(binding.Name) + "' cannot use register b" + std::to_string(binding.BindPoint);
                return false;
            }
        }
        if (!used)
            return true;

        // 変数は GenerateHlsl が宣言の順に書いたので、番号が m_properties の番号と同じになる
        auto* constants = reflection.GetConstantBufferByName(std::string(buffer.name).c_str());
        D3D12_SHADER_BUFFER_DESC desc{};
        CheckDX12Result(constants->GetDesc(&desc), "Failed to reflect the Properties.");
        m_constantBufferSize = desc.Size;
        for (UINT index = 0; index < desc.Variables; ++index)
        {
            D3D12_SHADER_VARIABLE_DESC variable{};
            CheckDX12Result(constants->GetVariableByIndex(index)->GetDesc(&variable), "Failed to reflect a Property.");
            if ((variable.uFlags & D3D_SVF_USED) != 0)
            {
                m_properties[index].offset = variable.StartOffset;
                m_properties[index].size = variable.Size;
            }
        }
        return true;
    }

    PackedProperties PropertyLayout::Pack(std::span<const MaterialPropertyValue> values) const
    {
        PackedProperties result;
        result.constants.resize(m_constantBufferSize);
        for (std::size_t index = 0; index < m_properties.size(); ++index)
        {
            const auto& property = m_properties[index];
            if (property.offset == UINT32_MAX)
                continue;

            // Texture の番号はレンダー側が書く。float3x3 だけは、行ごとに 16 バイト境界へ揃える
            auto* out = result.constants.data() + property.offset;
            if (const auto* texture = std::get_if<AssetHandle<Texture>>(&values[index]))
                result.textures.push_back({ property.offset, *texture, property.blackFallback });
            else if (const auto* matrix = std::get_if<Matrix3x3>(&values[index]))
            {
                for (std::size_t row = 0; row < 3; ++row)
                    std::memcpy(out + row * 16, matrix->m[row], sizeof(matrix->m[row]));
            }
            else
                WriteInstanceField(out, values[index]);
        }
        return result;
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
