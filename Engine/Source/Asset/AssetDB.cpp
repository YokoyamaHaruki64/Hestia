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
#include "Asset/AssetTraits.h"
#include "Log/Logger.h"

#include <format>

namespace Hestia
{
    void AssetDB::Initialize(const std::filesystem::path& assetsRoot, const std::filesystem::path& builtinRoot)
    {
        // 両方のルートを走査する。項目ごとの不正は除いて記録し、ルートを走査できない場合だけ終了する
        std::vector<AssetInfo> scanned;
        const auto scanRoot = [&](const std::filesystem::path& root, bool builtin)
        {
            // SDK 側は読み取り専用のため、不足した .meta を作らずに除く
            std::vector<AssetInfo> entries;
            std::vector<std::string> rejected;
            std::vector<std::string> warnings;
            std::string error;
            if (!AssetMetadata::Scan(root, {}, entries, rejected, warnings, error, !builtin))
                Logger::Fatal("AssetDB could not scan the Asset root " + error);

            for (const auto& warning : warnings)
                Logger::Warning("AssetDB " + warning);
            for (const auto& reason : rejected)
                Logger::Error("AssetDB excluded " + reason);
            for (auto& info : entries)
            {
                info.builtin = builtin;
                scanned.push_back(std::move(info));
            }
        };
        if (!builtinRoot.empty())
            scanRoot(builtinRoot, true);
        scanRoot(assetsRoot, false);

        // 組み込み Mesh は物理ファイルを持たない仮想項目として、ファイルと同じ索引に入れる。名前とGUIDの重複も同じ検査で除く
        for (const auto& mesh : GetBuiltinMeshes())
            scanned.push_back({ mesh.guid, AssetType::Mesh, std::string(mesh.name), true, true });

        // SDK とゲームは同じ相対パス・GUID 空間を共有する。重なった項目はどれが正しいか決められないためすべて除く
        std::unordered_map<std::string, std::size_t> pathCounts;
        std::unordered_map<AssetGuid, std::size_t, AssetGuid::Hash> guidCounts;
        for (const auto& info : scanned)
        {
            ++pathCounts[ToLowerAscii(info.path)];
            ++guidCounts[info.guid];
        }

        m_root = assetsRoot;
        m_builtinRoot = builtinRoot;
        m_entries.clear();
        m_paths.clear();
        for (auto& info : scanned)
        {
            auto key = ToLowerAscii(info.path);
            if (pathCounts[key] > 1 || guidCounts[info.guid] > 1)
            {
                const auto& root = info.builtin ? builtinRoot : assetsRoot;
                Logger::Error(std::format("AssetDB excluded '{}': Duplicate path or GUID {} across the Asset roots",
                    PathToUtf8(root / PathFromUtf8(info.path)), AssetMetadata::FormatGuid(info.guid)));
                continue;
            }
            m_paths.emplace(std::move(key), info.guid);
            m_entries.emplace(info.guid, std::move(info));
        }
        ++m_revision;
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
        if (info.isVirtual)
            return {};

        const auto& root = info.builtin ? m_builtinRoot : m_root;
        return PathToUtf8(root / PathFromUtf8(info.path));
    }

    std::filesystem::path AssetDB::SourcePath(std::string_view relativePath) const
    {
        // 絶対パスと親ディレクトリへ抜けるパスはゲーム Asset ルート外として拒否する
        const auto path = PathFromUtf8(relativePath).lexically_normal();
        if (m_root.empty() || path.empty() || path.has_root_path() || *path.begin() == L"..")
            return {};

        return m_root / path;
    }

    bool AssetDB::RegisterFile(std::string_view relativePath)
    {
        // ルート外を拒否し、索引と同じ正規化済みの相対パス表記に揃える
        const auto source = SourcePath(relativePath);
        if (source.empty())
            return false;

        // 上書き保存では登録済みのため、SDK Asset でなければそのまま成功とする
        const auto path = PathToUtf8(source.lexically_relative(m_root));
        if (const auto* existing = FindByPath(path))
            return !existing->builtin;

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
        if (m_entries.contains(info.guid))
        {
            Logger::Error("AssetDB duplicate GUID for '" + path + "'");
            return false;
        }

        info.path = path;
        const auto guid = info.guid;
        m_entries.emplace(guid, std::move(info));
        m_paths.emplace(ToLowerAscii(path), guid);
        ++m_revision;
        return true;
    }

    bool AssetDB::UpdatePath(const AssetGuid& guid, std::string_view relativePath)
    {
        // SDK Asset は読み取り専用のため移動できない
        const auto found = m_entries.find(guid);
        if (found == m_entries.end() || found->second.builtin)
            return false;

        // 大文字小文字だけの改名では既存のパス索引がそのまま使える
        const auto source = SourcePath(relativePath);
        if (source.empty())
            return false;
        auto path = PathToUtf8(source.lexically_relative(m_root));
        const auto key = ToLowerAscii(path);
        const auto previous = ToLowerAscii(found->second.path);
        if (key != previous)
        {
            // 移動先が他の Asset と衝突した場合は元の索引を残して失敗する
            if (!m_paths.emplace(key, guid).second)
                return false;
            m_paths.erase(previous);
        }

        found->second.path = std::move(path);
        ++m_revision;
        return true;
    }

    void AssetDB::Unregister(const AssetGuid& guid)
    {
        const auto found = m_entries.find(guid);
        if (found == m_entries.end() || found->second.builtin)
            return;

        m_paths.erase(ToLowerAscii(found->second.path));
        m_entries.erase(found);
        ++m_revision;
    }

}
