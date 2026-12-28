/*=============================================================================

 File   : ShaderLoading.h
 Desc   : シェーダーの DSL の読み込みで共通に使う処理を宣言する。

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _SHADER_LOADING_H_
#define _SHADER_LOADING_H_

#include <filesystem>
#include <initializer_list>
#include <memory>
#include <string>
#include <string_view>

#include "Asset/AssetTraits.h"
#include "Asset/MaterialShader.h"
#include "Asset/PropertyLayout.h"
#include "Asset/ShaderFile.h"
#include "Graphics/DX12Types.h"
#include "Log/Logger.h"

namespace Hestia
{
    // Properties の置き場所。Forward の .matsh は .litsh の計算も取り込むため、名前と番号を分ける
    inline constexpr PropertyBuffer MATERIAL_PROPERTIES{ "PerMaterial", MATERIAL_CONSTANT_BUFFER_REGISTER };
    inline constexpr PropertyBuffer SHADING_MODEL_PROPERTIES{ "ShadingModelBuffer", SHADING_MODEL_CONSTANT_BUFFER_REGISTER };

    /// @brief シェーダーの DSL のファイルを読み、既定の Texture まで読み込む。.matsh・.scrsh・.litsh で共通
    /// @param path UTF-8 の物理パス
    /// @param kind MaterialShader など、ファイルの先頭に書くべき語
    /// @param filePath 絶対パスの出力先。診断と include の解決に使う
    bool LoadShaderFile(const std::string& path, std::string_view kind, std::filesystem::path& filePath,
        ShaderFile& file, std::string& error);

    /// @brief シェーダーの DSL のファイルから Asset を作る。失敗したら理由をログに出し、nullptr を返す
    /// @param compile 読んだ中身から Asset を作る関数。失敗したら error に理由を書き、nullptr を返す。path は絶対パス
    template<class T>
    std::unique_ptr<T> LoadShader(const AssetSource& source, std::string_view kind,
        std::unique_ptr<T> (*compile)(const AssetSource& source, const std::filesystem::path& path, ShaderFile& file, std::string& error))
    {
        std::string error;
        std::filesystem::path path;
        ShaderFile file;
        std::unique_ptr<T> shader;
        if (LoadShaderFile(source.path, kind, path, file, error))
            shader = compile(source, path, file, error);
        if (!shader)
            Logger::Error(std::string(kind) + " [" + source.path + "]: " + error);
        return shader;
    }

    /// @brief 範囲に書かれた入口の #pragma が、使える種類だけか確かめる
    bool CheckShaderEntries(const ShaderBlock& block, std::initializer_list<std::string_view> stages, std::string& error);

    /// @brief .matsh の全 Pass をコンパイルする
    /// @param path 元のファイルのパス。診断と include の解決に使い、読み込みはしない
    /// @return 設定か HLSL に誤りがある: nullptr
    std::unique_ptr<MaterialShader> CompileMaterialShader(const std::filesystem::path& path, ShaderFile file,
        const std::filesystem::path& builtinRoot, std::string& error);
}

#endif // _SHADER_LOADING_H_
