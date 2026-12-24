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
        DirectX::ScratchImage decodedImage;
        const HRESULT loadResult = DirectX::LoadFromWICFile(
            filePath.c_str(), source.info.linear ? DirectX::WIC_FLAGS_IGNORE_SRGB : DirectX::WIC_FLAGS_DEFAULT_SRGB,
            &metadata, decodedImage);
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
        const DirectX::Image* sourceImage = decodedImage.GetImage(0, 0, 0);
        if (sourceImage == nullptr)
        {
            Logger::Error("Texture decoder returned no image data");
            return nullptr;
        }

        DirectX::ScratchImage convertedImage;
        const DirectX::Image* uploadImage = sourceImage;
        if (sourceImage->format != targetFormat)
        {
            const HRESULT convertResult = DirectX::Convert(
                *sourceImage,
                targetFormat,
                DirectX::TEX_FILTER_DEFAULT,
                DirectX::TEX_THRESHOLD_DEFAULT,
                convertedImage);
            if (FAILED(convertResult))
            {
                Logger::Error("Texture pixels could not be converted to RGBA8");
                return nullptr;
            }

            uploadImage = convertedImage.GetImage(0, 0, 0);
            if (uploadImage == nullptr)
            {
                Logger::Error("Texture conversion returned no image data");
                return nullptr;
            }
        }

        // 登録後の転送まで画素を持たせ、GPU 転送の成否によらず CPU Asset を残す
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
        auto pixelOwner = std::make_shared<DirectX::ScratchImage>(
            uploadImage == sourceImage ? std::move(decodedImage) : std::move(convertedImage));
        const DirectX::Image* ownedImage = pixelOwner->GetImage(0, 0, 0);
        if (ownedImage == nullptr)
        {
            Logger::Error("Texture conversion returned no image data");
            return nullptr;
        }
        texture->pendingPixels = { ownedImage->pixels, ownedImage->rowPitch, ownedImage->slicePitch, std::move(pixelOwner) };
        return texture;
    }

    void AssetTraits<Texture>::OnRegistered(AssetHandle<Texture> handle, Texture& texture)
    {
        // 転送の依頼で画素の所有をコマンドへ移し、CPU Asset には持ち続けない
        auto pixels = std::exchange(texture.pendingPixels, {});
        if (!GraphicsSystem::UploadTexture(handle, texture.desc, pixels.data, pixels.rowPitch, pixels.slicePitch,
            std::move(pixels.owner)))
            Logger::Error("Texture was cached on CPU but GPU upload failed");
    }
}
