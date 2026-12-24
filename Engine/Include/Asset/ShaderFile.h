/*=============================================================================

 File   : ShaderFile.h
 Desc   : シェーダーの DSL の構文と、読んだ結果の型を宣言する。

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _SHADER_FILE_H_
#define _SHADER_FILE_H_

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "Asset/MaterialProperty.h"

namespace Hestia
{
    /// @brief key = value, value; の形の設定。書ける名前と値は、シェーダーの種類ごとの読み込みが決める
    struct ShaderSetting
    {
        std::string key;
        std::vector<std::string> values;        // 1 個以上
        std::size_t line = 0;
    };

    /// @brief #pragma vertex VSMain のような、入口の関数の指定
    struct ShaderEntry
    {
        std::string stage;
        std::string function;
        std::size_t line = 0;
    };

    /// @brief 設定と HLSL を書ける範囲。ファイル全体の { } と、Pass ごとの { }
    struct ShaderBlock
    {
        std::string name;
        std::size_t line = 0;
        std::vector<ShaderSetting> settings;
        std::vector<ShaderEntry> entries;
        std::string hlsl;                       // 入口の #pragma の行は、行数を保って空にしてある
        bool hasHlsl = false;

        /// @return 書かれていない: 空
        std::string FindEntry(std::string_view stage) const;
    };

    /// @brief [InstancedStruct] の 1 項目
    struct ShaderInstanceField
    {
        std::string name;
        MaterialPropertyValue defaultValue;
    };

    /// @brief Textures の 1 項目
    struct ShaderTexture
    {
        std::string name;
        std::uint32_t divisor = 1;              // 画面の大きさを割る数
        std::string format;
        std::size_t line = 0;
    };

    /// @brief .matsh・.scrsh・.litsh の中身。どれも同じ構文なので、書かれていることをそのまま持つ
    struct ShaderFile
    {
        std::string kind;                       // MaterialShader など、先頭の語
        ShaderBlock root;                       // ファイル全体の設定と、全 Pass で共有する HLSL
        std::vector<MaterialPropertyDesc> properties;
        std::string instanceStructName;         // [InstancedStruct] がなければ空
        std::vector<ShaderInstanceField> instanceFields;
        std::vector<ShaderTexture> textures;
        std::vector<ShaderBlock> passes;
    };

    /// @brief シェーダーの DSL の構文を読む。設定の名前と値、必要な項目が揃っているかは確かめない
    /// @param source UTF-8 の 1 ファイル分
    /// @param out 失敗したときは変えない
    /// @param error 行番号と理由。成功したときは空
    bool ParseShaderFile(std::string_view source, ShaderFile& out, std::string& error);

    /// @brief 行番号を付けたエラー文を作る
    std::string FormatShaderError(std::size_t line, std::string_view reason);

    /// @brief 関数を別の入口で包むための、関数の宣言
    struct ShaderFunction
    {
        std::string attributes;                 // [earlydepthstencil] など。なければ空
        std::string returnType;
        std::string semantic;                   // 戻り値のセマンティクス。なければ空
        std::string parameters;                 // 引数リストの中身。引数がなければ空
        std::string arguments;                  // 呼び出しに書く、引数の名前の並び
        std::size_t argumentCount = 0;
        std::string instanceID;                 // SV_InstanceID を受け取る引数の名前。なければ空
    };

    /// @brief HLSL に直接書かれた関数の定義を探す。include の先は見ない
    bool FindShaderFunction(std::string_view hlsl, std::string_view name, ShaderFunction& out);
}

#endif // _SHADER_FILE_H_
