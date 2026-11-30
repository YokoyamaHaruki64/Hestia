/*=============================================================================

 File   : AssetDB.cpp
 Desc   : .metaを走査してAssetのGUIDとPathを索引化する。

------------------------------------------------------------------------------

 Date   : 2026/10/15
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Utility/Include/StringUtils.h"
#include "Asset/AssetDB.h"
#include "Log/Logger.h"

#include <format>

namespace Hestia
{
    bool AssetDB::Initialize(const std::filesystem::path& assetsRoot, const std::filesystem::path& builtinRoot)
    {
        // 片方の走査や重複検査が失敗した場合は途中の索引を公開しない
        decltype(m_entries) entries;
        decltype(m_paths) paths;
        const auto indexRoot = [&](const std::filesystem::path& root, bool builtin)
        {
            std::vector<AssetInfo> scanned;
            std::vector<std::string> warnings;
            std::string error;
            const bool success = AssetMetadata::Scan(root, {}, scanned, warnings, error, !builtin);
            for (const auto& warning : warnings)
                Logger::Warning(warning);
            if (!success)
            {
                Logger::Error("AssetDB " + error);
                return false;
            }

            // SDK とゲームの両方を同じ相対パス・GUID 空間に登録する
            for (auto& info : scanned)
            {
                auto key = ToLowerAscii(info.m_path);
                const auto existingPath = paths.find(key);
                const auto existingGuid = entries.find(existingPath == paths.end() ? info.m_guid : existingPath->second);
                if (existingGuid != entries.end())
                {
                    const auto& existing = existingGuid->second;
                    const auto& existingRoot = existing.m_builtin ? builtinRoot : assetsRoot;
                    Logger::Error(std::format("AssetDB duplicate {}: '{}' and '{}'",
                        existingPath == paths.end() ? "GUID" : "path",
                        PathToUtf8(existingRoot / PathFromUtf8(existing.m_path)),
                        PathToUtf8(root / PathFromUtf8(info.m_path))));
                    return false;
                }
                info.m_builtin = builtin;
                paths.emplace(std::move(key), info.m_guid);
                entries.emplace(info.m_guid, std::move(info));
            }
            return true;
        };

        if ((!builtinRoot.empty() && !indexRoot(builtinRoot, true)) || !indexRoot(assetsRoot, false))
            return false;
        m_root = assetsRoot;
        m_builtinRoot = builtinRoot;
        m_entries.swap(entries);
        m_paths.swap(paths);
        return true;
    }

    const AssetInfo* AssetDB::FindByGuid(const AssetGuid& guid) const
    {
        const auto found = m_entries.find(guid);
        return found == m_entries.end() ? nullptr : &found->second;
    }

    const AssetInfo* AssetDB::FindByPath(std::string_view path) const
    {
        const auto normalized = PathFromUtf8(path).lexically_normal();
        const auto found = m_paths.find(ToLowerAscii(PathToUtf8(normalized)));
        return found == m_paths.end() ? nullptr : FindByGuid(found->second);
    }

    std::string AssetDB::SourcePath(const AssetInfo& info) const
    {
        const auto& root = info.m_builtin ? m_builtinRoot : m_root;
        return PathToUtf8(root / PathFromUtf8(info.m_path));
    }

    std::filesystem::path AssetDB::SourcePath(std::string_view relativePath) const
    {
        const auto path = PathFromUtf8(relativePath).lexically_normal();
        if (m_root.empty() || path.empty() || path.has_root_path() || *path.begin() == L"..")
            return {};

        return m_root / path;
    }

    bool AssetDB::RegisterFile(std::string_view relativePath)
    {
        const auto source = SourcePath(relativePath);
        if (source.empty())
            return false;

        const auto path = PathToUtf8(source.lexically_relative(m_root));
        if (const auto* existing = FindByPath(path))
            return !existing->m_builtin;

        // メタデータを確定し、GUIDとパスの両方で引ける状態にする
        AssetInfo info;
        std::string error;
        if (!AssetMetadata::Ensure(source, info, error))
        {
            Logger::Error("AssetDB " + error);
            return false;
        }
        if (m_entries.contains(info.m_guid))
        {
            Logger::Error("AssetDB duplicate GUID for '" + path + "'");
            return false;
        }

        info.m_path = path;
        const auto guid = info.m_guid;
        m_entries.emplace(guid, std::move(info));
        m_paths.emplace(ToLowerAscii(path), guid);
        return true;
    }

    bool AssetDB::SaveModelMeta(const AssetInfo& previous, const AssetInfo& updated) const
    {
        if (previous.m_subAssets == updated.m_subAssets && previous.m_materials == updated.m_materials)
            return true;

        if (previous.m_builtin)
        {
            Logger::Error("AssetDB cannot update SDK model metadata: " + SourcePath(previous));
            return false;
        }

        std::string error;
        if (AssetMetadata::SaveModel(PathFromUtf8(SourcePath(updated)), updated, error))
            return true;

        Logger::Error("AssetDB " + error);
        return false;
    }
}
