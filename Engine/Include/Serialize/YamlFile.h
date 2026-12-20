/*=============================================================================

 File   : YamlFile.h
 Desc   : Assetで共有するYAMLのファイル入出力と値変換

------------------------------------------------------------------------------

 Date   : 2026/11/26
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _YAML_FILE_H_
#define _YAML_FILE_H_

#include <charconv>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

#include "RapidYaml/rapidyaml.hpp"
#include "Serialize/SerializedEntity.h"

namespace Hestia
{
    namespace YamlReader
    {
        /// @brief UTF-8のファイルを読み込み、文書を所有するTreeを返す
        /// @param path 入力ファイル
        /// @param error 失敗理由の出力先
        /// @return 成功時はTree、読み込み・構文エラー時はstd::nullopt
        std::optional<ryml::Tree> Read(const std::filesystem::path& path, std::string& error);
    }

    /// @brief RapidYAML の文字列を借用する。参照先は Tree の生存中だけ有効
    inline std::string_view YamlView(ryml::csubstr text) { return { text.str, text.len }; }

    /// @brief 文字列全体を数値として読み取る。空文字や余分な文字を含む場合は失敗
    template<class T>
    bool ReadYamlNumber(std::string_view text, T& value)
    {
        if (text.empty())
            return false;
        const auto end = text.data() + text.size();
        const auto result = std::from_chars(text.data(), end, value);
        return result.ec == std::errc{} && result.ptr == end;
    }

    /// @brief 値を持つノードの文字列全体を数値として読み取る
    template<class T>
    bool ReadYamlNumber(ryml::ConstNodeRef node, T& value)
    {
        return node.readable() && node.has_val() && ReadYamlNumber(YamlView(node.val()), value);
    }

    /// @brief YAMLのスカラー、配列またはAssetGuidを保存値へ変換する
    std::optional<SerializedValue> ReadYamlValue(ryml::ConstNodeRef node);

    /// @brief 保存値を指定のノードへ書き込む
    void WriteYamlValue(ryml::NodeRef node, const SerializedValue& value);
}

#endif // _YAML_FILE_H_
