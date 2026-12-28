/*=============================================================================

 File   : TextureLoader.cpp
 Desc   : 画像ファイルを Texture へデコードし、登録後に GPU へ転送する。

------------------------------------------------------------------------------

 Date   : 2026/10/15
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Utility/Include/StringUtils.h"
#include "Asset/AssetTraits.h"

#include <filesystem>
#include <memory>
#include <string>

#include "DirectXTex/DirectXTex.h"
#include "Graphics/GraphicsSystem.h"
#include "Log/Logger.h"

namespace Hestia
{
    std::unique_ptr<Texture> AssetTraits<Texture>::Load(const AssetSource& source)
    {
        // 画像を CPU 上でデコード
        const auto filePath = PathFromUtf8(source.path);
        DirectX::TexMetadata metadata = {};
        auto image = std::make_shared<DirectX::ScratchImage>();
        const HRESULT loadResult = DirectX::LoadFromWICFile(
            filePath.c_str(), source.info.linear ? DirectX::WIC_FLAGS_IGNORE_SRGB : DirectX::WIC_FLAGS_DEFAULT_SRGB,
            &metadata, *image);
        if (FAILED(loadResult) || metadata.dimension != DirectX::TEX_DIMENSION_TEXTURE2D ||
            metadata.arraySize != 1 || metadata.mipLevels != 1 ||
            metadata.width > std::numeric_limits<uint32_t>::max() ||
            metadata.height > std::numeric_limits<uint32_t>::max())
        {
            Logger::Error("Texture file could not be decoded as a single 2D image");
            return nullptr;
        }

        // 画素の値は変えずに RGBA8 へ揃え、sRGB からリニアへの変換は GPU のサンプリングに任せる
        const bool isSrgb = !source.info.linear;
        const DXGI_FORMAT targetFormat = isSrgb
            ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB
            : DXGI_FORMAT_R8G8B8A8_UNORM;
        if (metadata.format != targetFormat)
        {
            auto converted = std::make_shared<DirectX::ScratchImage>();
            const HRESULT convertResult = DirectX::Convert(
                *image->GetImage(0, 0, 0),
                targetFormat,
                DirectX::TEX_FILTER_DEFAULT,
                DirectX::TEX_THRESHOLD_DEFAULT,
                *converted);
            if (FAILED(convertResult))
            {
                Logger::Error("Texture pixels could not be converted to RGBA8");
                return nullptr;
            }
            image = std::move(converted);
        }

        // 寸法と形式はここで 1 回だけ検証する。登録と GPU 転送は検証済みとして扱う
        auto texture = std::make_unique<Texture>();
        texture->desc.width = static_cast<uint32_t>(metadata.width);
        texture->desc.height = static_cast<uint32_t>(metadata.height);
        texture->desc.mipLevels = 1;
        texture->desc.format = isSrgb ? TextureFormat::RGBA8Srgb : TextureFormat::RGBA8Unorm;
        if (!texture->desc.IsValid())
        {
            Logger::Error("Texture description is invalid");
            return nullptr;
        }

        // レンダースレッドの転送まで画素を保持させるため、複製せず所有権ごと渡す
        const DirectX::Image& pixels = *image->GetImage(0, 0, 0);
        texture->pendingPixels = { pixels.pixels, pixels.rowPitch, pixels.slicePitch, std::move(image) };
        return texture;
    }

    void AssetTraits<Texture>::OnRegistered(AssetHandle<Texture> handle, Texture& texture)
    {
        // 転送の依頼で画素の所有をコマンドへ移し、CPU Asset には持ち続けない
        auto pixels = std::exchange(texture.pendingPixels, {});
        GraphicsSystem::UploadTexture(handle, texture.desc, pixels.data, pixels.rowPitch, pixels.slicePitch,
            std::move(pixels.owner));
    }
}
