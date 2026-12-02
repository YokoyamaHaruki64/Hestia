/*=============================================================================

 File   : AssetMetadata.cpp
 Desc   : Assetメタデータを検証・生成し、索引に必要な値を返す。

------------------------------------------------------------------------------

 Date   : 2026/11/25
 Author : Yokoyama Haruki

=============================================================================*/

#include "Engine/Include/Asset/AssetMetadata.h"
#include "Utility/Include/StringUtils.h"
#include "Utility/Include/WindowsHeaders.h"

#include "RapidYaml/rapidyaml.hpp"

#include <algorithm>
#include <bit>
#include <charconv>
#include <format>
#include <fstream>
#include <iterator>
#include <objbase.h>
#include <optional>
#include <unordered_map>
#include <unordered_set>

#pragma comment(lib, "ole32.lib")

namespace Hestia
{
    namespace
    {
        const std::unordered_map<std::string_view, AssetType> SUPPORTED_EXTENSIONS =
        {
            { ".mesh", AssetType::Mesh },
            { ".png", AssetType::Texture },
            { ".matsh", AssetType::MaterialShader },
            { ".material", AssetType::Material },
            { ".prefab", AssetType::Prefab },
            { ".scene", AssetType::Scene },
            { ".cpp", AssetType::Script },
        };

        std::string_view TypeName(AssetType type)
        {
            switch (type)
            {
            case AssetType::Mesh: return "Mesh";
            case AssetType::Texture: return "Texture";
            case AssetType::MaterialShader: return "MaterialShader";
            case AssetType::Material: return "Material";
            case AssetType::Prefab: return "Prefab";
            case AssetType::Scene: return "Scene";
            case AssetType::Script: return "Script";
            }
            return {};
        }

        bool MetaError(std::string& error, const std::filesystem::path& path, std::string_view reason)
        {
            error = std::format("'{}': {}", PathToUtf8(path), reason);
            return false;
        }

        std::filesystem::path MetadataPath(std::filesystem::path source)
        {
            source += L".meta";
            return source;
        }

        bool ReadId(ryml::ConstNodeRef node, uint32_t& value)
        {
            if (!node.has_val() || node.val().empty())
                return false;

            const auto text = node.val();
            const auto result = std::from_chars(text.begin(), text.end(), value);
            return result.ec == std::errc{} && result.ptr == text.end() && value != 0;
        }

        bool ReadFile(const std::filesystem::path& path, AssetInfo& info, std::string& error)
        {
            std::ifstream file(path, std::ios::binary);
            if (!file)
                return MetaError(error, path, "Could not open .meta");

            const std::string source((std::istreambuf_iterator<char>(file)), {});
            if (file.bad())
                return MetaError(error, path, "Could not read .meta");

            // RapidYAMLの構文エラーを初期化の失敗として返す
            struct ParseError { std::string m_message; };
            auto callbacks = ryml::get_callbacks();
            callbacks.set_error_parse([](ryml::csubstr message, const ryml::ErrorDataParse& data, void*)
            {
                throw ParseError{ std::format("Line {}, column {}: {}",
                    data.ymlloc.line, data.ymlloc.col, std::string_view(message.str, message.len)) };
            });

            ryml::EventHandlerTree handler(callbacks);
            ryml::Parser parser(&handler);
            ryml::Tree tree;
            try
            {
                tree = ryml::parse_in_arena(&parser, ryml::to_csubstr(source));
            }
            catch (const ParseError& failure)
            {
                return MetaError(error, path, failure.m_message);
            }

            // ファイル形式、型、GUID を確認する
            const auto root = tree.crootref();
            if (!root.is_map())
                return MetaError(error, path, "Expected a YAML map");

            std::unordered_set<std::string_view> keys;
            for (const auto field : root.children())
            {
                if (!keys.emplace(field.key().str, field.key().len).second)
                    return MetaError(error, path, "Duplicate .meta field");
            }

            const auto version = root.find_child("version");
            uint32_t number = 0;
            if (version.readable() && (!ReadId(version, number) || number != 1))
                return MetaError(error, path, "Unsupported .meta version");

            // 型とGUIDを確認する
            const auto type = root.find_child("type");
            const auto expected = TypeName(info.m_type);    // 型は拡張子により決定済み
            if (!type.readable() || !type.has_val() || type.val() != ryml::to_csubstr(expected))
                return MetaError(error, path, "type does not match the source extension");

            const auto guid = root.find_child("guid");
            if (!guid.readable() || !guid.has_val() ||
                !(info.m_guid = AssetMetadata::ParseGuid({ guid.val().str, guid.val().len })))
                return MetaError(error, path, "Invalid or missing GUID");

            return true;
        }

        bool WriteFile(const std::filesystem::path& path, const AssetInfo& info, std::string& error)
        {
            ryml::Tree tree;
            auto root = tree.rootref();
            root |= ryml::MAP;
            root["version"].save(1);
            root["type"].save(ryml::to_csubstr(TypeName(info.m_type)));
            root["guid"].save(ryml::to_csubstr(AssetMetadata::FormatGuid(info.m_guid)));
            // 全項目を書いてから新規 .meta を公開し、既存の GUID を上書きしない
            auto temporary = path;
            temporary += L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
            std::ofstream file(temporary, std::ios::binary);
            file << ryml::emitrs_yaml<std::string>(tree);
            file.close();
            if (file && MoveFileExW(temporary.c_str(), path.c_str(), 0))
                return true;

            std::error_code ignored;
            std::filesystem::remove(temporary, ignored);
            return MetaError(error, path, "Could not write .meta");
        }

        bool CreateFileMetadata(const std::filesystem::path& path, AssetInfo& info, std::string& error)
        {
            info.m_guid = AssetMetadata::GenerateGuid();
            if (!info.m_guid)
                return MetaError(error, path, "Could not generate GUID");
            return WriteFile(path, info, error);
        }
    }

    AssetGuid AssetMetadata::ParseGuid(std::string_view text)
    {
        if (text.size() != 36)
            return {};

        const std::wstring formatted = L"{" + std::wstring(text.begin(), text.end()) + L"}";
        GUID guid{};
        if (FAILED(IIDFromString(formatted.c_str(), &guid)))
            return {};

        return { std::bit_cast<decltype(AssetGuid::m_words)>(guid) };
    }

    std::string AssetMetadata::FormatGuid(AssetGuid assetGuid)
    {
        const GUID guid = std::bit_cast<GUID>(assetGuid.m_words);
        wchar_t text[39]{};
        StringFromGUID2(guid, text, static_cast<int>(std::size(text)));
        std::string result;
        result.reserve(36);
        for (const wchar_t c : std::wstring_view(text + 1, 36))
            result.push_back(static_cast<char>(c));
        return ToLowerAscii(result);
    }

    bool AssetMetadata::Read(const std::filesystem::path& source, AssetInfo& info, std::string& error)
    {
        const auto type = SUPPORTED_EXTENSIONS.find(ToLowerAscii(PathToUtf8(source.extension())));
        if (type == SUPPORTED_EXTENSIONS.end())
            return MetaError(error, source, "Unsupported asset extension");

        AssetInfo metadata;
        metadata.m_type = type->second;
        if (!ReadFile(MetadataPath(source), metadata, error))
            return false;

        info = std::move(metadata);
        return true;
    }

    AssetGuid AssetMetadata::GenerateGuid()
    {
        GUID guid{};
        if (FAILED(CoCreateGuid(&guid)))
            return {};
        return { std::bit_cast<decltype(AssetGuid::m_words)>(guid) };
    }

    bool AssetMetadata::Write(const std::filesystem::path& source, const AssetInfo& info, std::string& error)
    {
        const auto type = SUPPORTED_EXTENSIONS.find(ToLowerAscii(PathToUtf8(source.extension())));
        if (type == SUPPORTED_EXTENSIONS.end() || type->second != info.m_type || !info.m_guid)
            return MetaError(error, source, "Invalid Asset type or GUID");
        return WriteFile(MetadataPath(source), info, error);
    }

    bool AssetMetadata::Scan(const std::filesystem::path& root, std::span<const std::string_view> extensions,
        std::vector<AssetInfo>& entries, std::vector<std::string>& warnings, std::string& error,
        bool createMissingMetadata)
    {
        // 空の絞り込みは全拡張子を対象にする
        std::vector<std::string> filter;
        for (const auto extension : extensions)
        {
            auto normalized = ToLowerAscii(extension);
            if (!SUPPORTED_EXTENSIONS.contains(normalized))
                return MetaError(error, root, "Unsupported asset extension: " + normalized);

            filter.push_back(std::move(normalized));
        }
        const auto isSelected = [&](std::string_view extension)
        {
            return filter.empty() || std::ranges::find(filter, extension) != filter.end();
        };

        // 既存のメタデータを検証し、不足している元ファイルはGUIDが空のまま控える
        std::vector<AssetInfo> scanned;
        std::unordered_map<AssetGuid, std::string, AssetGuid::Hash> guids;
        std::error_code status;
        for (std::filesystem::recursive_directory_iterator it(root, status), end;
            !status && it != end; it.increment(status))
        {
            const auto& path = it->path();
            const bool isFile = it->is_regular_file(status);
            if (status)
                return MetaError(error, path, status.message());
            if (!isFile)
                continue;

            const auto extension = ToLowerAscii(PathToUtf8(path.extension()));
            if (extension == ".meta")
            {
                auto source = path;
                source.replace_extension();
                const auto sourceExtension = ToLowerAscii(PathToUtf8(source.extension()));
                if (!SUPPORTED_EXTENSIONS.contains(sourceExtension) || !isSelected(sourceExtension))
                    continue;
                const bool exists = std::filesystem::exists(source, status);
                if (status)
                    return MetaError(error, path, status.message());
                if (!exists)
                    warnings.push_back(std::format("Asset source is missing for '{}': '{}'",
                        PathToUtf8(path), PathToUtf8(source)));
                continue;
            }

            const auto type = SUPPORTED_EXTENSIONS.find(extension);
            if (type == SUPPORTED_EXTENSIONS.end() || !isSelected(extension))
                continue;

            AssetInfo info;
            info.m_type = type->second;
            info.m_path = PathToUtf8(path.lexically_relative(root));
            const auto meta = MetadataPath(path);
            const bool exists = std::filesystem::exists(meta, status);
            if (status)
                return MetaError(error, meta, status.message());
            if (exists)
            {
                if (!ReadFile(meta, info, error))
                    return false;
                const auto [existing, inserted] = guids.emplace(info.m_guid, info.m_path);
                if (!inserted)
                    return MetaError(error, path, std::format("Duplicate GUID also used by '{}'",
                        PathToUtf8(root / PathFromUtf8(existing->second))));
            }
            else if (!createMissingMetadata || info.m_type == AssetType::Mesh ||
                info.m_type == AssetType::Material || info.m_type == AssetType::Prefab)
            {
                return MetaError(error, meta, "Required Asset metadata is missing");
            }

            scanned.push_back(std::move(info));
        }

        if (status)
            return MetaError(error, root, status.message());

        // 不正な既存ファイルがないことを確認してから不足分を公開する
        for (auto& info : scanned)
        {
            if (!info.m_guid && !CreateFileMetadata(MetadataPath(root / PathFromUtf8(info.m_path)), info, error))
                return false;
        }

        entries = std::move(scanned);
        return true;
    }
}
