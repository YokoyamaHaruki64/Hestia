/*=============================================================================

 File   : MaterialShader.cpp
 Desc   : MaterialShader の共通レイアウト、Property 検索、参照解除を実装する。

------------------------------------------------------------------------------

 Date   : 2026/11/06
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Asset/MaterialShader.h"

#include <cstring>

#include "Asset/Material.h"
#include "Log/Logger.h"

namespace Hestia
{
    void WriteInstanceField(std::byte* out, const MaterialPropertyValue& value)
    {
        // bool は HLSL の 4 バイトへ広げ、Texture はフィールドを持たないため書き込まない
        std::visit([out](const auto& field)
        {
            using T = std::decay_t<decltype(field)>;
            if constexpr (std::is_same_v<T, bool>)
            {
                const uint32_t encoded = field ? 1u : 0u;
                std::memcpy(out, &encoded, sizeof(encoded));
            }
            else if constexpr (!std::is_same_v<T, AssetHandle<Texture>>)
                std::memcpy(out, &field, sizeof(field));
        }, value);
    }

    std::unique_ptr<MaterialShader> MaterialShader::Create(
        std::string name, std::vector<MaterialPropertyDesc> properties,
        uint32_t constantBufferSize, std::vector<MaterialShaderPass> passes, InstanceLayout layout, bool usesInstances)
    {
        if (name.empty())
        {
            Logger::Error("MaterialShader requires a name");
            return nullptr;
        }

        // DX12 が Stream を固定スロットとして使えるよう、作成時に範囲と重複を確認
        for (const auto& pass : passes)
        {
            std::array<bool, static_cast<std::size_t>(VertexStream::Count)> usedStreams{};
            for (const auto stream : pass.pipeline.requiredVertexStreams)
            {
                const auto slot = static_cast<std::size_t>(stream);
                if (slot >= usedStreams.size() || usedStreams[slot])
                {
                    Logger::Error("MaterialShader Pass has an invalid or duplicate vertex stream");
                    return nullptr;
                }
                usedStreams[slot] = true;
            }
        }

        // private コンストラクタのため make_unique は使えない
        auto shader = std::unique_ptr<MaterialShader>(new MaterialShader());
        shader->m_propertyIndices.reserve(properties.size());
        std::vector<std::pair<uint32_t, uint32_t>> constantRanges;

        // 共通レイアウトを受け取る境界で Property 名と配置を検証
        for (std::size_t index = 0; index < properties.size(); ++index)
        {
            const MaterialPropertyDesc& property = properties[index];
            const MaterialPropertyID id = Material::MakePropertyID(property.name);
            if (property.name.empty() || !shader->m_propertyIndices.emplace(id, index).second)
            {
                Logger::Error("MaterialShader has an empty, duplicate, or colliding property name");
                return nullptr;
            }

            if (property.offset == UINT32_MAX)
                continue;

            // Texture の配置には GPU 同期時に uint32_t の SRV インデックスを書き込む
            const bool isTexture = std::holds_alternative<AssetHandle<Texture>>(property.defaultValue);
            const bool validSize = isTexture
                ? property.size == sizeof(uint32_t) && property.offset % sizeof(uint32_t) == 0
                : property.size >= Material::GetPackedConstantSize(property);
            if (!validSize || property.offset > constantBufferSize ||
                property.size > constantBufferSize - property.offset)
            {
                Logger::Error("MaterialShader property exceeds the constant buffer layout");
                return nullptr;
            }

            constantRanges.emplace_back(property.offset, property.offset + property.size);
        }

        // 隣接範囲の交差を調べ、別の Property の書き換えを防ぐ
        std::ranges::sort(constantRanges);
        for (std::size_t index = 1; index < constantRanges.size(); ++index)
        {
            if (constantRanges[index].first < constantRanges[index - 1].second)
            {
                Logger::Error("MaterialShader constant buffer properties overlap");
                return nullptr;
            }
        }

        // 全検証を通過してから定義を格納する
        shader->m_name = std::move(name);
        shader->m_properties = std::move(properties);
        shader->m_constantBufferSize = constantBufferSize;
        shader->m_passes = std::move(passes);
        // CPU 上だけで作る Shader も、既定の World 行列を同じ形式で保持する
        if (layout.defaultTemplate.empty())
        {
            const auto identity = Matrix4x4::Identity();
            layout.defaultTemplate.resize(layout.stride);
            std::memcpy(layout.defaultTemplate.data(), &identity, sizeof(identity));
        }
        shader->m_instanceLayout = std::move(layout);
        shader->m_usesInstances = usesInstances;
        return shader;
    }

    MaterialShader::~MaterialShader()
    {
        // Shader が先に破棄される場合も Material の借用参照を解除
        for (Material* material : m_materials)
            material->OnShaderDestroyed();
    }

    const MaterialPropertyDesc* MaterialShader::FindProperty(MaterialPropertyID id) const
    {
        const auto found = m_propertyIndices.find(id);
        return found == m_propertyIndices.end() ? nullptr : &m_properties[found->second];
    }

    const MaterialPropertyDesc* MaterialShader::FindProperty(std::string_view name) const
    {
        return FindProperty(Material::MakePropertyID(name));
    }
}
