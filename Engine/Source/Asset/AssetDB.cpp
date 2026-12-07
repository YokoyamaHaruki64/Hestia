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
        ++m_revision;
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

        // 書き出し時に確定した .meta を読み、同じ GUID で索引に追加する
        AssetInfo info;
        std::string error;
        std::error_code status;
        if (!std::filesystem::is_regular_file(source, status))
        {
            Logger::Error("AssetDB source file is missing: " + path);
            return false;
        }
        if (!AssetMetadata::Read(source, info, error))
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
        ++m_revision;
        return true;
    }

    bool AssetDB::UpdatePath(const AssetGuid& guid, std::string_view relativePath)
    {
        const auto found = m_entries.find(guid);
        if (found == m_entries.end() || found->second.m_builtin)
            return false;

        // 大文字小文字だけの改名では既存のパス索引がそのまま使える
        const auto source = SourcePath(relativePath);
        if (source.empty())
            return false;
        auto path = PathToUtf8(source.lexically_relative(m_root));
        const auto key = ToLowerAscii(path);
        const auto previous = ToLowerAscii(found->second.m_path);
        if (key != previous)
        {
            if (!m_paths.emplace(key, guid).second)
                return false;
            m_paths.erase(previous);
        }

        found->second.m_path = std::move(path);
        ++m_revision;
        return true;
    }

    void AssetDB::Unregister(const AssetGuid& guid)
    {
        const auto found = m_entries.find(guid);
        if (found == m_entries.end() || found->second.m_builtin)
            return;

        m_paths.erase(ToLowerAscii(found->second.m_path));
        m_entries.erase(found);
        ++m_revision;
    }

}
