/*=============================================================================

 File   : RapidYaml.cpp
 Desc   : 共用する RapidYAML の実装をコンパイルする。

------------------------------------------------------------------------------

 Date   : 2026/11/27
 Author : Yokoyama Haruki

=============================================================================*/

#define RYML_SINGLE_HDR_DEFINE_NOW
#include "RapidYaml/rapidyaml.hpp"

#include "RapidYamlIO.h"

#include <format>
#include <fstream>
#include <iterator>
#include <ostream>

namespace Hestia
{
    bool WriteYaml(std::ostream& output, const void* context)
    {
        const auto& tree = *static_cast<const ryml::Tree*>(context);
        const auto yaml = ryml::emitrs_yaml<std::string>(tree);
        return static_cast<bool>(output.write(yaml.data(), static_cast<std::streamsize>(yaml.size())));
    }

    bool ParseYaml(std::string_view text, ryml::Tree& tree, std::string& error, bool json)
    {
        // RapidYAML の構文エラーは例外で受け、呼び出し側には戻り値と理由で返す
        struct ParseError { std::string message; };
        auto callbacks = ryml::get_callbacks();
        callbacks.set_error_parse([](ryml::csubstr message, const ryml::ErrorDataParse& data, void*)
        {
            throw ParseError{ std::format("Line {}, column {}: {}",
                data.ymlloc.line, data.ymlloc.col, std::string_view(message.str, message.len)) };
        });

        ryml::EventHandlerTree handler(callbacks);
        ryml::Parser parser(&handler);
        const auto source = ryml::csubstr(text.data(), text.size());
        try
        {
            tree = json ? ryml::parse_json_in_arena(&parser, source) : ryml::parse_in_arena(&parser, source);
            return true;
        }
        catch (const ParseError& failure)
        {
            error = failure.message;
            return false;
        }
    }

    bool ReadYamlFile(const std::filesystem::path& path, ryml::Tree& tree, std::string& error)
    {
        // ファイルの本文を Tree の Arena へ取り込み、呼び出し元に所有権を渡す
        std::ifstream file(path, std::ios::binary);
        if (!file)
        {
            error = "Could not open file";
            return false;
        }

        const std::string source((std::istreambuf_iterator<char>(file)), {});
        if (file.bad())
        {
            error = "Could not read file";
            return false;
        }
        return ParseYaml(source, tree, error);
    }
}
