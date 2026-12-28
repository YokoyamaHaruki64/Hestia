/*=============================================================================

 File   : TextureCatalog.cpp
 Desc   : 画面用のテクスチャの名前と形式の一覧を実装する。

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Graphics/TextureCatalog.h"

#include "Graphics/DX12Support.h"
#include "Log/Logger.h"

#include <algorithm>
#include <array>
#include <utility>

namespace Hestia
{
    namespace
    {
        constexpr std::string_view PREVIOUS_PREFIX = "Previous";
        using TextureDescs = std::array<ViewTextureDesc, MAX_VIEW_TEXTURES>;

        // エンジンの名前を並べる。CS は sRGB 形式の UAV へ書けないため、sRGB の色は資源を TYPELESS にして使い方ごとに形式を選ぶ
        TextureDescs CreateEngineTextures()
        {
            using namespace ViewTextureId;
            TextureDescs descs;
            const auto color = [&](TextureId id, const char* name, DXGI_FORMAT format)
            {
                descs[id] = { .name = name, .format = format, .srv = format, .uav = format, .rtv = format };
            };
            const auto srgb = [&](TextureId id, const char* name)
            {
                descs[id] = { .name = name, .format = DXGI_FORMAT_R8G8B8A8_TYPELESS, .srv = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB,
                    .uav = DXGI_FORMAT_R8G8B8A8_UNORM, .rtv = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB };
            };

            color(SceneColor, "SceneColor", DXGI_FORMAT_R16G16B16A16_FLOAT);
            srgb(FinalColor, "FinalColor");
            srgb(GBuffer0, "GBuffer0");
            color(GBuffer1, "GBuffer1", DXGI_FORMAT_R16G16_UNORM);
            color(GBuffer2, "GBuffer2", DXGI_FORMAT_R8G8B8A8_UNORM);
            color(GBuffer3, "GBuffer3", DXGI_FORMAT_R11G11B10_FLOAT);
            color(MaterialMetadata, "MaterialMetadata", DXGI_FORMAT_R16_UINT);
            color(MotionVector, "MotionVector", DXGI_FORMAT_R16G16_FLOAT);
            descs[PreviousSceneColor] = { .name = "PreviousSceneColor", .previousOf = SceneColor };
            descs[SceneDepth] = { .name = "SceneDepth", .format = DXGI_FORMAT_R24G8_TYPELESS,
                .srv = DXGI_FORMAT_R24_UNORM_X8_TYPELESS, .dsv = DXGI_FORMAT_D24_UNORM_S8_UINT };
            descs[ShadowMap] = { .name = "ShadowMap", .format = DXGI_FORMAT_R32_TYPELESS, .srv = DXGI_FORMAT_R32_FLOAT,
                .dsv = DXGI_FORMAT_D32_FLOAT, .fixedSize = DX12_SHADOW_MAP_SIZE, .arraySize = 4, .optional = true };

            // 間接光は .scrsh が書く。書く効果がなければ、Lighting が環境色で補う
            color(IndirectDiffuse, "IndirectDiffuse", DXGI_FORMAT_R16G16B16A16_FLOAT);
            color(IndirectSpecular, "IndirectSpecular", DXGI_FORMAT_R16G16B16A16_FLOAT);
            descs[IndirectDiffuse].divisor = 2;
            descs[IndirectDiffuse].optional = true;
            descs[IndirectSpecular].optional = true;
            return descs;
        }

        TextureDescs s_descs = CreateEngineTextures();
        TextureId s_count = ViewTextureId::Count;       // s_descs の先頭から、名前の決まっている数
    }

    TextureId TextureCatalog::Find(std::string_view name)
    {
        const auto end = s_descs.begin() + s_count;
        const auto found = std::ranges::find(s_descs.begin(), end, name, &ViewTextureDesc::name);
        if (found != end)
            return static_cast<TextureId>(found - s_descs.begin());

        // 前フレームの画像を指す名前は、元の名前と結び付けておく
        const auto previousOf = name.starts_with(PREVIOUS_PREFIX) && name.size() > PREVIOUS_PREFIX.size()
            ? Find(name.substr(PREVIOUS_PREFIX.size())) : NO_TEXTURE;
        if (s_count >= MAX_VIEW_TEXTURES)
            Logger::Fatal("Exceeded the maximum number of view textures while adding '" + std::string(name) + "'");
        s_descs[s_count] = { .name = std::string(name), .previousOf = previousOf };
        return s_count++;
    }

    bool TextureCatalog::Declare(std::string_view name, std::uint32_t divisor, std::string_view format,
        const std::string& owner, std::string& error)
    {
        constexpr std::pair<std::string_view, DXGI_FORMAT> FORMATS[] = {
            { "RGBA16Float", DXGI_FORMAT_R16G16B16A16_FLOAT },
            { "R11G11B10Float", DXGI_FORMAT_R11G11B10_FLOAT },
            { "RGBA8", DXGI_FORMAT_R8G8B8A8_UNORM },
            { "R16Float", DXGI_FORMAT_R16_FLOAT },
        };
        const auto found = std::ranges::find(FORMATS, format, &std::pair<std::string_view, DXGI_FORMAT>::first);
        if (found == std::end(FORMATS))
        {
            error = "unsupported texture format '" + std::string(format) + "'";
            return false;
        }
        if (name.starts_with(PREVIOUS_PREFIX))
        {
            error = "texture names starting with 'Previous' refer to the previous frame and cannot be declared";
            return false;
        }

        // 名前は全体で共有するので、エンジンと他の .scrsh の名前とは重ねられない
        const auto id = Find(name);
        auto& desc = s_descs[id];
        if (desc.format != DXGI_FORMAT_UNKNOWN && desc.owner != owner)
        {
            error = "texture '" + std::string(name) + "' is already declared by " +
                (desc.owner.empty() ? "the engine" : "'" + desc.owner + "'");
            return false;
        }
        if (desc.srv == found->second && desc.divisor == divisor)
            return true;
        desc = { .name = std::string(name), .owner = owner, .format = found->second, .srv = found->second,
            .uav = found->second, .divisor = divisor };
        return true;
    }

    const ViewTextureDesc& TextureCatalog::Get(TextureId id)
    {
        return s_descs[id];
    }
}
