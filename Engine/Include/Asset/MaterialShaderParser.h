/*=============================================================================

 File   : MaterialShaderParser.h
 Desc   : MaterialShader DSL の解析結果と解析関数を定義する。

------------------------------------------------------------------------------

 Date   : 2026/11/06
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _MATERIAL_SHADER_PARSER_H_
#define _MATERIAL_SHADER_PARSER_H_

#include <string>
#include <string_view>
#include <vector>

#include "Asset/MaterialShader.h"

namespace Hestia
{
    /// @brief 型付き既定値と、HLSL 宣言・Texture 解決に必要な文字列
    struct ParsedMaterialShaderProperty
    {
        MaterialPropertyDesc desc;
        std::string hlslType;
        std::string textureName;    // Texture2D の既定 Texture の Asset パス。空または white は既定 Texture
    };

    /// @brief 固定描画状態と、コンパイル前の HLSL・エントリーポイント
    struct ParsedMaterialShaderPass
    {
        // Parser が Pass 情報と固定描画状態を設定し、Loader が Bytecode と入力レイアウトを補う
        MaterialShaderPass passDesc;
        std::string hlsl;         // HLSLコード
        std::string vertexEntry;  // VSエントリーポイント
        std::string pixelEntry;   // PSエントリーポイント

        // GBuffer用のPassはサーフェスシェーダーのエントリーポイントとShadingModel宣言も必要
        std::string surfaceEntry; // サーフェスシェーダーエントリーポイント
        std::string shadingModel; // サーフェスシェーダーのShadingModel宣言
    };

    /// @brief 入力順の型付きインスタンスフィールド
    struct ParsedInstanceField
    {
        std::string name;
        std::string hlslType;
        MaterialPropertyValue defaultValue;
    };

    /// @brief DSL の宣言順に Property と Pass を所有する解析結果
    struct ParsedMaterialShader
    {
        std::string name;
        std::string instanceStructName; // 空なら worldMatrix のみの構造体を生成
        std::vector<ParsedInstanceField> instanceFields;
        std::string sharedHlsl;         // 全 Pass の HLSL 先頭へ挿入する共通コード
        std::vector<ParsedMaterialShaderProperty> properties;
        std::vector<ParsedMaterialShaderPass> passes;
    };

    /// @brief UTF-8 の MaterialShader DSL を解析する
    /// @param source 1 ファイル分のテキスト
    /// @param out 成功時に解析結果を格納する。失敗時は変更しない
    /// @param error 失敗箇所と理由。成功時は空
    /// @return 解析成功: true / DSL の構文や宣言が不正: false
    bool ParseMaterialShader(std::string_view source, ParsedMaterialShader& out, std::string& error);

    /// @brief HLSL ソース上に直接書かれたエントリへ、改行数を保って ID の受け渡しを挿入する
    /// @return 定義を一意に決定して挿入できた場合 true
    bool InsertInstanceId(std::string& source, std::string_view entry, bool vertexStage, bool forwardToPixel);
}

#endif // _MATERIAL_SHADER_PARSER_H_
