/*=============================================================================

 File   : MaterialShaderLoader.cpp
 Desc   : .matsh を読み込み、MaterialShader Asset を登録する。

------------------------------------------------------------------------------

 Date   : 2026/11/06
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Utility/Include/StringUtils.h"
#include "Asset/AssetTraits.h"

#include <filesystem>
#include <fstream>
#include <iterator>

#include "Asset/AssetSystem.h"
#include "Asset/MaterialShaderParser.h"
#include "Graphics/DXMaterialShaderCompiler.h"
#include "Log/Logger.h"

namespace Hestia
{
    std::unique_ptr<MaterialShader> AssetTraits<MaterialShader>::Load(const AssetSource& source)
    {
        // エラー報告用のラムダ。呼び出し元に nullptr を返す
        const auto& path = source.path;
        const auto fail = [&path](std::string_view message)
        {
            Logger::Error("MaterialShader [" + path + "]: " + std::string(message));
            return std::unique_ptr<MaterialShader>{};
        };

        // UTF-8 のパスと DSL 本体を読み込み、すべての Pass を先に解析
        std::error_code pathError;
        const auto filePath = std::filesystem::absolute(
            PathFromUtf8(path), pathError);

        if (pathError)
            return fail("could not resolve the source path");

        std::ifstream file(filePath, std::ios::binary);

        if (!file)
            return fail("could not open file");

        const std::string text((std::istreambuf_iterator<char>(file)), {});
        ParsedMaterialShader parsed;

        std::string error;
        if (!ParseMaterialShader(text, parsed, error))
            return fail(error);

        // 解析済みのPassをコンパイルしMaterialの共通レイアウトを取得
        DXMaterialShaderCompiler::Result compiled;
        if (!DXMaterialShaderCompiler::Compile(filePath, parsed, compiled, error, source.builtinRoot))
            return fail(error);

        // 名前付きTextureはAssetDBで解決し、whiteは既定Texture用に空Handleを保持
        for (std::size_t index = 0; index < compiled.properties.size(); ++index)
        {
            // Compiler は parsed.properties の宣言順を保つため、同じ添字で対応付ける
            const std::string& textureName = parsed.properties[index].textureName;
            if (textureName.empty() || textureName == "white")
                continue;
            if (textureName == "black")
            {
                compiled.properties[index].blackFallback = true;
                continue;
            }

            const auto texture = AssetSystem::Load<Texture>(textureName);
            if (!texture.IsValid())
                return fail("could not resolve Texture '" + textureName + "'");

            compiled.properties[index].defaultValue = texture;
        }

        // Property ID と CBuffer 配置を検証して CPU Asset を構築する
        auto shader = MaterialShader::Create(
            std::move(parsed.name), std::move(compiled.properties),
            compiled.constantBufferSize, std::move(compiled.passes),
            std::move(compiled.instanceLayout), compiled.usesInstances);

        if (!shader)
            return fail("invalid MaterialShader definition");
        return shader;
    }
}
