/*=============================================================================

 File   : ShaderLoading.cpp
 Desc   : シェーダーの DSL の読み込みで共通に使う処理を実装する。

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Asset/ShaderLoading.h"

#include "Asset/AssetSystem.h"
#include "Utility/Include/StringUtils.h"

#include <algorithm>
#include <fstream>
#include <iterator>

namespace Hestia
{
    bool LoadShaderFile(const std::string& path, std::string_view kind, std::filesystem::path& filePath,
        ShaderFile& file, std::string& error)
    {
        std::error_code pathError;
        filePath = std::filesystem::absolute(PathFromUtf8(path), pathError);
        std::ifstream stream(filePath, std::ios::binary);
        if (pathError || !stream)
        {
            error = "could not open the file";
            return false;
        }
        if (!ParseShaderFile(std::string(std::istreambuf_iterator<char>(stream), {}), file, error))
            return false;
        if (file.kind != kind)
        {
            error = "expected '" + std::string(kind) + "' at the beginning of the file";
            return false;
        }

        // white と black は組み込みの Texture を使い、ほかは Asset のパスとして読む
        for (auto& property : file.properties)
        {
            property.blackFallback = property.defaultTexture == "black";
            if (property.defaultTexture.empty() || property.defaultTexture == "white" || property.blackFallback)
                continue;
            const auto texture = AssetSystem::Load<Texture>(property.defaultTexture);
            if (!texture.IsValid())
            {
                error = "could not resolve Texture '" + property.defaultTexture + "'";
                return false;
            }
            property.defaultValue = texture;
        }
        return true;
    }

    bool CheckShaderEntries(const ShaderBlock& block, std::initializer_list<std::string_view> stages, std::string& error)
    {
        const auto unexpected = std::ranges::find_if(block.entries, [stages](const ShaderEntry& entry)
        {
            return !std::ranges::contains(stages, std::string_view(entry.stage));
        });
        if (unexpected == block.entries.end())
            return true;
        error = FormatShaderError(unexpected->line, "'#pragma " + unexpected->stage + "' is not available here");
        return false;
    }
}
