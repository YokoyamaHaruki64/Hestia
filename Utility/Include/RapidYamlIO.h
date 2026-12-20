/*=============================================================================

 File   : RapidYamlIO.h
 Desc   : RapidYAML のツリーの解析とファイル出力を共通化する。

------------------------------------------------------------------------------

 Date   : 2026/12/04
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _RAPID_YAML_IO_H_
#define _RAPID_YAML_IO_H_

#include <filesystem>
#include <iosfwd>
#include <string>
#include <string_view>

#include "RapidYaml/rapidyaml.hpp"

namespace Hestia
{
    /// @brief WinFileSystem の writer として、context の ryml::Tree を YAML へ出力する。
    bool WriteYaml(std::ostream& output, const void* context);

    /// @brief YAML（json 指定時は JSON）の本文を tree の Arena へ解析する
    /// @param error 構文エラー時に行・列付きの理由を受け取る
    /// @return 成功: true / 構文エラー: false
    bool ParseYaml(std::string_view text, ryml::Tree& tree, std::string& error, bool json = false);

    /// @brief ファイル全体を読み込み、YAML として tree へ解析する
    /// @return 成功: true / 開けない・読めない・構文エラー: false（error に理由）
    bool ReadYamlFile(const std::filesystem::path& path, ryml::Tree& tree, std::string& error);
}

#endif // _RAPID_YAML_IO_H_
