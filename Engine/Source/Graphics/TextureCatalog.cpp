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
#include <utility>

namespace Hestia
{
    namespace
    {
        constexpr std::string_view PREVIOUS_PREFIX = "Previous";

        struct Storage
        {
            std::array<ViewTextureDesc, MAX_VIEW_TEXTURES> descs;
            TextureId count = ViewTextureId::Count;

            Storage();
        };

        // エンジンの名前を登録する。CS は sRGB 形式の UAV へ書けないため、sRGB の色は資源を TYPELESS にして使い方ごとに形式を選ぶ
        Storage::Storage()
        {
            using namespace ViewTextureId;
            constexpr auto NONE = DXGI_FORMAT_UNKNOWN;
            const auto color = [this](TextureId id, const char* name, DXGI_FORMAT format)
            {
                descs[id] = { .name = name, .format = format, .srv = format, .uav = format, .rtv = format };
            };
            const auto srgb = [this](TextureId id, const char* name)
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
                .srv = DXGI_FORMAT_R24_UNORM_X8_TYPELESS, .uav = NONE, .rtv = NONE, .dsv = DXGI_FORMAT_D24_UNORM_S8_UINT };
            descs[ShadowMap] = { .name = "ShadowMap", .format = DXGI_FORMAT_R32_TYPELESS, .srv = DX12_SHADOW_SRV_FORMAT,
                .uav = NONE, .rtv = NONE, .dsv = DX12_SHADOW_DEPTH_FORMAT, .fixedSize = DX12_SHADOW_MAP_SIZE,
                .arraySize = 4, .optional = true };

            // 間接光は .scrsh が書く。書く効果がなければ、Lighting が環境色で補う
            color(IndirectDiffuse, "IndirectDiffuse", DXGI_FORMAT_R16G16B16A16_FLOAT);
            color(IndirectSpecular, "IndirectSpecular", DXGI_FORMAT_R16G16B16A16_FLOAT);
            descs[IndirectDiffuse].divisor = 2;
            descs[IndirectDiffuse].optional = true;
            descs[IndirectSpecular].optional = true;
        }

        // 最初に使うときに、エンジンの名前を入れて作る
        Storage& GetStorage()
        {
            static Storage s_storage;
            return s_storage;
        }
    }

    TextureId TextureCatalog::Find(std::string_view name)
    {
        auto& [descs, count] = GetStorage();
        const auto found = std::ranges::find(descs.begin(), descs.begin() + count, name, &ViewTextureDesc::name);
        if (found != descs.begin() + count)
            return static_cast<TextureId>(found - descs.begin());

        // 前フレームの画像を指す名前は、元の名前と結び付けておく
        const auto previousOf = name.starts_with(PREVIOUS_PREFIX) && name.size() > PREVIOUS_PREFIX.size()
            ? Find(name.substr(PREVIOUS_PREFIX.size())) : NO_TEXTURE;
        if (count >= MAX_VIEW_TEXTURES)
            Logger::Fatal("Exceeded the maximum number of view textures while adding '" + std::string(name) + "'");
        descs[count] = { .name = std::string(name), .previousOf = previousOf };
        return count++;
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
        auto& desc = GetStorage().descs[id];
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
        return GetStorage().descs[id];
    }
}
