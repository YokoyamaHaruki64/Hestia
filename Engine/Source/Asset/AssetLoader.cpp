/*=============================================================================

 File   : AssetLoader.cpp
 Desc   : Texture Loader の初期化とロード境界を定義する。

------------------------------------------------------------------------------

 Date   : 2026/10/15
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Utility/Include/StringUtils.h"
#include "Asset/AssetLoader.h"

#include <filesystem>
#include <memory>
#include <string>

#include "Asset/AssetSystem.h"
#include "DirectXTex/DirectXTex.h"
#include "Graphics/GraphicsSystem.h"
#include "Log/Logger.h"

namespace Hestia
{
    bool AssetLoader<Texture>::Initialize(GraphicsSystem* graphics)
    {
        if (graphics == nullptr)
            return false;

        m_graphics = graphics;
        return true;
    }

    AssetHandle<Texture> AssetLoader<Texture>::Load(
        const AssetGuid& ref, std::string_view path)
    {
        // 画像を CPU 上でデコード
        const auto filePath = PathFromUtf8(path);
        DirectX::TexMetadata metadata = {};
        DirectX::ScratchImage decodedImage;
        const HRESULT loadResult = DirectX::LoadFromWICFile(
            filePath.c_str(), DirectX::WIC_FLAGS_NONE, &metadata, decodedImage);
        if (FAILED(loadResult) || metadata.dimension != DirectX::TEX_DIMENSION_TEXTURE2D ||
            metadata.arraySize != 1 || metadata.mipLevels != 1 ||
            metadata.width > std::numeric_limits<uint32_t>::max() ||
            metadata.height > std::numeric_limits<uint32_t>::max())
        {
            Logger::Error("Texture file could not be decoded as a single 2D image");
            return {};
        }

        // 元画像の sRGB 指定を保ったまま RGBA8 へ揃える
        const bool isSrgb = DirectX::IsSRGB(metadata.format);
        const DXGI_FORMAT targetFormat = isSrgb
            ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB
            : DXGI_FORMAT_R8G8B8A8_UNORM;
        const DirectX::Image* sourceImage = decodedImage.GetImage(0, 0, 0);
        if (sourceImage == nullptr)
        {
            Logger::Error("Texture decoder returned no image data");
            return {};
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
                return {};
            }

            uploadImage = convertedImage.GetImage(0, 0, 0);
            if (uploadImage == nullptr)
            {
                Logger::Error("Texture conversion returned no image data");
                return {};
            }
        }

        // CPU Asset を先に登録し、GPU Upload の成否によらず Handle を返せるようにする
        auto texture = std::make_unique<Texture>();
        texture->desc.width = static_cast<uint32_t>(metadata.width);
        texture->desc.height = static_cast<uint32_t>(metadata.height);
        texture->desc.mipLevels = 1;
        texture->desc.format = isSrgb ? TextureFormat::RGBA8Srgb : TextureFormat::RGBA8Unorm;
        if (!texture->desc.IsValid())
        {
            Logger::Error("Texture description is invalid");
            return {};
        }

        const TextureDesc textureDesc = texture->desc;
        const AssetHandle<Texture> handle = AssetSystem::RegisterFromLoader(
            ref, std::move(texture));
        if (!handle.IsValid())
            return {};

        // レンダースレッドの Upload まで画素を保持させるため、複製せず所有権ごと渡す
        auto pixelOwner = std::make_shared<DirectX::ScratchImage>(
            uploadImage == sourceImage ? std::move(decodedImage) : std::move(convertedImage));
        const DirectX::Image* ownedImage = pixelOwner->GetImage(0, 0, 0);
        if (ownedImage == nullptr || !m_graphics->UploadTexture(
            handle,
            textureDesc,
            ownedImage->pixels,
            ownedImage->rowPitch,
            ownedImage->slicePitch,
            std::move(pixelOwner)))
            Logger::Error("Texture was cached on CPU but GPU upload failed");

        return handle;
    }
}
