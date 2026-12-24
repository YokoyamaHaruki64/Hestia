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
            else if constexpr (std::is_same_v<T, HDRColor>)
            {
                const Color scaled = field.GetScaled();
                std::memcpy(out, &scaled, sizeof(scaled));
            }
            else if constexpr (!std::is_same_v<T, AssetHandle<Texture>>)
                std::memcpy(out, &field, sizeof(field));
        }, value);
    }

    std::unique_ptr<MaterialShader> MaterialShader::Create(
        std::string name, std::vector<MaterialPropertyDesc> properties,
        uint32_t constantBufferSize, std::vector<MaterialShaderPass> passes, InstanceLayout layout, bool usesInstances)
    {
        auto propertyLayout = PropertyLayout::Create(std::move(properties), constantBufferSize);
        return propertyLayout ? Create(std::move(name), std::move(*propertyLayout), std::move(passes), std::move(layout), usesInstances)
            : nullptr;
    }

    std::unique_ptr<MaterialShader> MaterialShader::Create(std::string name, PropertyLayout properties,
        std::vector<MaterialShaderPass> passes, InstanceLayout layout, bool usesInstances)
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
        shader->m_name = std::move(name);
        shader->m_properties = std::move(properties);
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
}
