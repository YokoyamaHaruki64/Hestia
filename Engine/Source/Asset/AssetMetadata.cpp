/*=============================================================================

 File   : AssetMetadata.cpp
 Desc   : Assetメタデータを検証・生成し、索引に必要な値を返す。

------------------------------------------------------------------------------

 Date   : 2026/11/25
 Author : Yokoyama Haruki

=============================================================================*/

#include "Engine/Include/Asset/AssetMetadata.h"
#include "Utility/Include/StringUtils.h"
#include "Utility/Include/WinFileSystem.h"
#include "Utility/Include/RapidYamlIO.h"
#include "Utility/Include/WindowsHeaders.h"

#include "RapidYaml/rapidyaml.hpp"

#include <algorithm>
#include <bit>
#include <charconv>
#include <format>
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
            { ".scrsh", AssetType::ScreenEffect },
            { ".litsh", AssetType::LightingShader },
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
            case AssetType::ScreenEffect: return "ScreenEffect";
            case AssetType::LightingShader: return "LightingShader";
            case AssetType::Prefab: return "Prefab";
            case AssetType::Scene: return "Scene";
            case AssetType::Script: return "Script";
            case AssetType::None: break;
            }
            return {};
        }

        bool MetaError(std::string& error, const std::filesystem::path& path, std::string_view reason)
        {
            error = std::format("'{}': {}", PathToUtf8(path), reason);
            return false;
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
            // 読み込みと構文エラーを、.meta のパス付きの理由として返す
            ryml::Tree tree;
            std::string reason;
            if (!ReadYamlFile(path, tree, reason))
                return MetaError(error, path, reason);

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
            const auto expected = TypeName(info.type);    // 型は拡張子により決定済み
            if (!type.readable() || !type.has_val() || type.val() != ryml::to_csubstr(expected))
                return MetaError(error, path, "type does not match the source extension");

            const auto guid = root.find_child("guid");
            if (!guid.readable() || !guid.has_val() ||
                !(info.guid = AssetMetadata::ParseGuid({ guid.val().str, guid.val().len })))
                return MetaError(error, path, "Invalid or missing GUID");

            // 色空間は、データ用の Texture だけが書く
            const auto colorSpace = root.find_child("colorSpace");
            if (colorSpace.readable())
            {
                if (info.type != AssetType::Texture || !colorSpace.has_val() ||
                    (colorSpace.val() != "linear" && colorSpace.val() != "srgb"))
                    return MetaError(error, path, "colorSpace must be 'linear' or 'srgb' on a Texture");
                info.linear = colorSpace.val() == "linear";
            }
            return true;
        }

        bool WriteFile(const std::filesystem::path& path, const AssetInfo& info, std::string& error)
        {
            ryml::Tree tree;
            auto root = tree.rootref();
            root |= ryml::MAP;
            root["version"].save(1);
            root["type"].save(ryml::to_csubstr(TypeName(info.type)));
            root["guid"].save(ryml::to_csubstr(AssetMetadata::FormatGuid(info.guid)));
            if (info.linear)
                root["colorSpace"].set_val("linear");
            // 全項目を書いてから新規 .meta を公開し、既存の GUID を上書きしない
            if (WinFileSystem::WriteFile(path, false, WriteYaml, &tree))
                return true;

            return MetaError(error, path, "Could not write .meta");
        }

        bool CreateFileMetadata(const std::filesystem::path& path, AssetInfo& info, std::string& error)
        {
            info.guid = AssetMetadata::GenerateGuid();
            if (!info.guid)
                return MetaError(error, path, "Could not generate GUID");
            return WriteFile(path, info, error);
        }
    }

    std::filesystem::path AssetMetadata::MetadataPath(std::filesystem::path source)
    {
        source += L".meta";
        return source;
    }

    AssetGuid AssetMetadata::ParseGuid(std::string_view text)
    {
        if (text.size() != 36)
            return {};

        const std::wstring formatted = L"{" + std::wstring(text.begin(), text.end()) + L"}";
        GUID guid{};
        if (FAILED(IIDFromString(formatted.c_str(), &guid)))
            return {};

        return { std::bit_cast<decltype(AssetGuid::words)>(guid) };
    }

    std::string AssetMetadata::FormatGuid(AssetGuid assetGuid)
    {
        const GUID guid = std::bit_cast<GUID>(assetGuid.words);
        wchar_t text[39]{};
        StringFromGUID2(guid, text, static_cast<int>(std::size(text)));
        std::string result;
        result.reserve(36);
        for (const wchar_t c : std::wstring_view(text + 1, 36))
            result.push_back(static_cast<char>(c));
        return ToLowerAscii(result);
    }

    AssetType AssetMetadata::GetType(const std::filesystem::path& path)
    {
        const auto found = SUPPORTED_EXTENSIONS.find(ToLowerAscii(PathToUtf8(path.extension())));
        return found == SUPPORTED_EXTENSIONS.end() ? AssetType::None : found->second;
    }

    bool AssetMetadata::Read(const std::filesystem::path& source, AssetInfo& info, std::string& error)
    {
        const auto type = GetType(source);
        if (type == AssetType::None)
            return MetaError(error, source, "Unsupported asset extension");

        AssetInfo metadata;
        metadata.type = type;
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
        return { std::bit_cast<decltype(AssetGuid::words)>(guid) };
    }

    bool AssetMetadata::Write(const std::filesystem::path& source, const AssetInfo& info, std::string& error)
    {
        const auto type = GetType(source);
        if (type == AssetType::None || type != info.type || !info.guid)
            return MetaError(error, source, "Invalid Asset type or GUID");
        return WriteFile(MetadataPath(source), info, error);
    }

    bool AssetMetadata::Scan(const std::filesystem::path& root, std::span<const std::string_view> extensions,
        std::vector<AssetInfo>& entries, std::vector<std::string>& rejected, std::vector<std::string>& warnings,
        std::string& error, bool createMissingMetadata)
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
        // 不正な.metaと不足した必須の.metaは、その項目だけを除いて走査を続ける
        std::vector<AssetInfo> scanned;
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
            info.type = type->second;
            info.path = PathToUtf8(path.lexically_relative(root));
            const auto meta = MetadataPath(path);
            const bool exists = std::filesystem::exists(meta, status);
            if (status)
                return MetaError(error, meta, status.message());
            if (exists)
            {
                std::string reason;
                if (!ReadFile(meta, info, reason))
                {
                    rejected.push_back(std::move(reason));
                    continue;
                }
            }
            else if (!createMissingMetadata || info.type == AssetType::Mesh ||
                info.type == AssetType::Material || info.type == AssetType::Prefab)
            {
                rejected.push_back(std::format("'{}': Required Asset metadata is missing", PathToUtf8(meta)));
                continue;
            }

            scanned.push_back(std::move(info));
        }

        if (status)
            return MetaError(error, root, status.message());

        // GUIDが重複した項目は、どれが正しいか決められないためすべて除く
        std::unordered_map<AssetGuid, std::size_t, AssetGuid::Hash> guidCounts;
        for (const auto& info : scanned)
        {
            if (info.guid)
                ++guidCounts[info.guid];
        }
        std::erase_if(scanned, [&](const AssetInfo& info)
        {
            if (!info.guid || guidCounts[info.guid] < 2)
                return false;
            rejected.push_back(std::format("'{}': Duplicate GUID {}",
                PathToUtf8(root / PathFromUtf8(info.path)), FormatGuid(info.guid)));
            return true;
        });

        // 既存の.metaを検証し終えてから不足分を作る。作れなかった項目は除く
        std::erase_if(scanned, [&](AssetInfo& info)
        {
            std::string reason;
            if (info.guid || CreateFileMetadata(MetadataPath(root / PathFromUtf8(info.path)), info, reason))
                return false;
            rejected.push_back(std::move(reason));
            return true;
        });

        entries = std::move(scanned);
        return true;
    }
}
