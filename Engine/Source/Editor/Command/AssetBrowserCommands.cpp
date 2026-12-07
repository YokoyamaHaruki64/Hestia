/*=============================================================================

 File   : AssetBrowserCommands.cpp
 Desc   : Asset Browser のファイルとフォルダの操作を扱う

------------------------------------------------------------------------------

 Date   : 2026/12/06
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Editor/Command/AssetBrowserCommands.h"

#include <algorithm>
#include <ranges>
#include <unordered_set>
#include <utility>
#include <vector>

#include "Asset/AssetDB.h"
#include "Asset/AssetMetadata.h"
#include "Asset/ModelImporter.h"
#include "Log/Logger.h"
#include "Scene/SceneSystem.h"
#include "Utility/Include/StringUtils.h"
#include "Utility/Include/WinFileSystem.h"

namespace Hestia
{
    CreateFolderCmd::CreateFolderCmd(AssetDB& database, std::string path, bool& foldersDirty, std::string* created)
        : m_database(database), m_path(std::move(path)), m_foldersDirty(foldersDirty), m_created(created)
    {
    }

    EditorCommandResult CreateFolderCmd::Execute()
    {
        const auto result = Redo();
        if (result == EditorCommandResult::Applied && m_created)
            *m_created = m_path;
        return result;
    }

    EditorCommandResult CreateFolderCmd::Redo()
    {
        // 既存フォルダは自分の作成結果に含めない
        const auto path = m_database.SourcePath(m_path);
        std::error_code status;
        bool exists = false;
        if (m_path.empty() || path.empty() || !std::filesystem::is_directory(path.parent_path(), status) ||
            !WinFileSystem::ExistsItem(path, exists) || exists ||
            !WinFileSystem::CreateFolder(path))
            return EditorCommandResult::Rejected;
        m_foldersDirty = true;
        return EditorCommandResult::Applied;
    }

    EditorCommandResult CreateFolderCmd::Undo()
    {
        if (!WinFileSystem::DeleteItem(m_database.SourcePath(m_path), WinFileSystem::DeleteMode::EmptyFolderOnly))
            return EditorCommandResult::Rejected;
        m_foldersDirty = true;
        return EditorCommandResult::Applied;
    }

    MoveAssetItemCmd::MoveAssetItemCmd(AssetDB& database, AssetGuid guid, std::string from, std::string to)
        : m_database(database), m_guid(guid), m_from(std::move(from)), m_to(std::move(to))
    {
    }

    EditorCommandResult MoveAssetItemCmd::Execute()
    {
        return Move(m_from, m_to);
    }

    EditorCommandResult MoveAssetItemCmd::Undo()
    {
        return Move(m_to, m_from);
    }

    EditorCommandResult MoveAssetItemCmd::Redo()
    {
        return Move(m_from, m_to);
    }

    EditorCommandResult MoveAssetItemCmd::Move(const std::string& from, const std::string& to)
    {
        // 履歴が指すファイルと GUID が今も同じ組であることを確認する
        const auto* current = m_database.FindByGuid(m_guid);
        if (!current || current->m_builtin || current->m_path != from)
            return EditorCommandResult::Expired;
        if (from == to)
            return EditorCommandResult::NoChange;
        const auto source = m_database.SourcePath(from);
        const auto target = m_database.SourcePath(to);
        const auto* other = m_database.FindByPath(to);
        if (target.empty() || (other && other != current) || AssetMetadata::GetType(target) != current->m_type)
            return EditorCommandResult::Rejected;
        AssetInfo metadata;
        std::string error;
        if (!AssetMetadata::Read(source, metadata, error) || metadata.m_guid != m_guid)
            return EditorCommandResult::Expired;

        // 本体と .meta の移動を揃えてから、参照に使うパスを切り替える
        if (!WinFileSystem::MoveItem(source, target))
            return EditorCommandResult::Rejected;
        if (!WinFileSystem::MoveItem(AssetMetadata::MetadataPath(source), AssetMetadata::MetadataPath(target)))
        {
            if (!WinFileSystem::MoveItem(target, source))
                Logger::Error("Could not restore Asset after a metadata move failure: " + from);
            return EditorCommandResult::Rejected;
        }
        if (m_database.UpdatePath(m_guid, to))
            return EditorCommandResult::Applied;

        const bool restoredMetadata = WinFileSystem::MoveItem(AssetMetadata::MetadataPath(target), AssetMetadata::MetadataPath(source));
        const bool restoredSource = WinFileSystem::MoveItem(target, source);
        if (!restoredMetadata || !restoredSource)
            Logger::Error("Could not restore Asset after an index update failure: " + from);
        return EditorCommandResult::Rejected;
    }

    RenameFolderCmd::RenameFolderCmd(AssetDB& database, std::string from, std::string to, bool& foldersDirty)
        : m_database(database), m_from(std::move(from)), m_to(std::move(to)), m_foldersDirty(foldersDirty)
    {
    }

    EditorCommandResult RenameFolderCmd::Execute()
    {
        return Rename(m_from, m_to);
    }

    EditorCommandResult RenameFolderCmd::Undo()
    {
        return Rename(m_to, m_from);
    }

    EditorCommandResult RenameFolderCmd::Redo()
    {
        return Rename(m_from, m_to);
    }

    EditorCommandResult RenameFolderCmd::Rename(const std::string& from, const std::string& to)
    {
        if (from == to)
            return EditorCommandResult::NoChange;
        const auto source = m_database.SourcePath(from);
        const auto target = m_database.SourcePath(to);
        std::error_code error;
        if (source.empty() || target.empty() || source.filename() == L"." || target.filename() == L"." ||
            source.parent_path() != target.parent_path() || !std::filesystem::is_directory(source, error))
            return EditorCommandResult::Rejected;

        // 配下の GUID と新旧パスを確定し、索引が他の Asset と衝突する場合は移動前に止める
        struct PathChange
        {
            AssetGuid m_guid;
            std::string m_oldPath;
            std::string m_newPath;
        };
        std::vector<PathChange> changes;
        const auto prefix = ToLowerAscii(from) + '/';
        for (const auto& [guid, info] : m_database.GetEntries())
        {
            if (info.m_builtin || !ToLowerAscii(info.m_path).starts_with(prefix))
                continue;
            auto newPath = to + info.m_path.substr(from.size());
            if (const auto* other = m_database.FindByPath(newPath); other && other->m_guid != guid)
                return EditorCommandResult::Rejected;
            changes.push_back({ guid, info.m_path, std::move(newPath) });
        }
        if (!WinFileSystem::RenameItem(source, target.filename()))
            return EditorCommandResult::Rejected;

        // フォルダの改名が通ってから、配下の各 Asset を同じ GUID で新しいパスへ切り替える
        for (auto change = changes.begin(); change != changes.end(); ++change)
        {
            if (m_database.UpdatePath(change->m_guid, change->m_newPath))
                continue;

            if (!WinFileSystem::MoveItem(target, source))
                Logger::Error("Could not restore folder after an index update failure: " + from);
            for (auto previous = changes.begin(); previous != change; ++previous)
                m_database.UpdatePath(previous->m_guid, previous->m_oldPath);
            return EditorCommandResult::Rejected;
        }
        m_foldersDirty = true;
        return EditorCommandResult::Applied;
    }

    DeleteAssetItemCmd::DeleteAssetItemCmd(AssetDB& database, AssetGuid guid, std::string path, bool& foldersDirty)
        : m_database(database), m_guid(guid), m_path(std::move(path)), m_foldersDirty(foldersDirty)
    {
    }

    EditorCommandResult DeleteAssetItemCmd::Execute()
    {
        const auto path = m_database.SourcePath(m_path);
        if (path.empty() || path.filename() == L"." || !path.has_filename())
            return EditorCommandResult::Rejected;

        // 開いている Scene と、その Scene を含むフォルダは復元先を失わないよう保護する
        const auto scene = ToLowerAscii(SceneSystem::GetCurrentScenePath());
        const auto key = ToLowerAscii(m_path);
        const auto prefix = key + '/';
        if (scene == key || (!m_guid && scene.starts_with(prefix)))
        {
            Logger::Warning("Cannot delete an item containing the open Scene: " + m_path);
            return EditorCommandResult::Rejected;
        }

        bool deleted = false;
        std::vector<AssetGuid> affected;
        if (m_guid)
        {
            // 確認した後で移動された Asset や、別の GUID に置き換わったファイルは対象から外す
            const auto* info = m_database.FindByGuid(m_guid);
            AssetInfo metadata;
            std::string error;
            std::error_code status;
            if (!info || info->m_builtin || info->m_path != m_path ||
                !std::filesystem::is_regular_file(path, status) ||
                !AssetMetadata::Read(path, metadata, error) || metadata.m_guid != m_guid)
                return EditorCommandResult::Expired;

            affected.push_back(m_guid);
            deleted = WinFileSystem::DeleteItem(path) && WinFileSystem::DeleteItem(AssetMetadata::MetadataPath(path));
        }
        else
        {
            std::error_code error;
            if (!std::filesystem::is_directory(path, error))
                return EditorCommandResult::Expired;
            for (const auto& [guid, info] : m_database.GetEntries())
            {
                if (!info.m_builtin && ToLowerAscii(info.m_path).starts_with(prefix))
                    affected.push_back(guid);
            }
            deleted = WinFileSystem::DeleteItem(path);
        }

        // Shell が途中で中断した場合は、実際に本体がなくなった登録だけを外す
        for (const auto& guid : affected)
        {
            bool exists = true;
            const auto& info = *m_database.FindByGuid(guid);
            if (deleted || (WinFileSystem::ExistsItem(m_database.SourcePath(info.m_path), exists) && !exists))
                m_database.Unregister(guid);
        }
        m_foldersDirty = true;
        if (!deleted)
            Logger::Error("Could not delete Asset Browser item: " + m_path);
        return deleted ? EditorCommandResult::Applied : EditorCommandResult::Rejected;
    }

    DropItemCmd::DropItemCmd(AssetDB& database, std::vector<std::filesystem::path> sources, std::string directory,
        bool& foldersDirty)
        : m_database(database), m_sources(std::move(sources)), m_directory(std::move(directory)),
          m_foldersDirty(foldersDirty)
    {
    }

    EditorCommandResult DropItemCmd::Execute()
    {
        const auto root = m_database.SourcePath(".");
        const auto destination = m_database.SourcePath(m_directory);
        if (root.empty() || destination.empty() || m_sources.empty())
            return EditorCommandResult::Rejected;

        // 切り戻しには、今回確保した出力ルートと登録だけを記録する
        std::vector<std::filesystem::path> written;
        std::vector<AssetGuid> registered;
        const auto reject = [&](std::string_view reason)
        {
            Logger::Error("Could not import dropped items: " + std::string(reason));
            for (const auto& guid : registered)
                m_database.Unregister(guid);
            for (const auto& path : written | std::views::reverse)
            {
                std::error_code error;
                std::filesystem::remove_all(path, error);
                if (error)
                    Logger::Error("Could not remove incomplete drop output '" + PathToUtf8(path) + "': " + error.message());
            }
            return EditorCommandResult::Rejected;
        };

        // 複数選択と隣接 .meta を一件にまとめ、同名の別ファイルは上書きしない
        std::vector<std::filesystem::path> sources;
        const auto include = [&](const std::filesystem::path& source)
        {
            if (std::ranges::find(sources, source) == sources.end())
                sources.push_back(source);
        };
        for (const auto& source : m_sources)
        {
            include(source);
            if (AssetMetadata::GetType(source) != AssetType::None)
            {
                bool hasMetadata = false;
                const auto meta = AssetMetadata::MetadataPath(source);
                if (!WinFileSystem::ExistsItem(meta, hasMetadata))
                    return reject(PathToUtf8(meta));
                if (hasMetadata)
                    include(meta);
            }
        }
        std::unordered_set<std::string> destinations;
        for (const auto& source : sources)
        {
            const auto target = destination / source.filename();
            bool exists = false;
            if (!source.has_filename() || !destinations.insert(ToLowerAscii(PathToUtf8(target))).second ||
                !WinFileSystem::ExistsItem(target, exists) || exists)
                return reject("copy destination is unavailable: " + PathToUtf8(target));
        }
        for (const auto& source : sources)
        {
            const auto target = destination / source.filename();
            if (!WinFileSystem::CopyItem(source, target))
                return reject(PathToUtf8(target));
            written.push_back(target);
        }

        // OBJ や glTF の相対参照が解決できるよう、全コピーの完了後に変換を始める
        std::vector<std::filesystem::path> files;
        for (const auto& path : written)
        {
            std::error_code error;
            if (std::filesystem::is_directory(path, error))
            {
                for (std::filesystem::recursive_directory_iterator item(path, error), end;
                    !error && item != end; item.increment(error))
                {
                    if (item->is_regular_file(error))
                        files.push_back(item->path());
                    if (error)
                        break;
                }
            }
            else if (!error)
                files.push_back(path);
            if (error)
                return reject(error.message());
        }
        std::unordered_set<std::string> copied;
        for (const auto& file : files)
            copied.insert(ToLowerAscii(PathToUtf8(file.lexically_normal())));
        const auto wasCopied = [&](const std::filesystem::path& path)
        {
            return copied.contains(ToLowerAscii(PathToUtf8(path.lexically_normal())));
        };

        // 既存の .meta は読み直し、索引に登録する前に同じ GUID が存在しないことを確かめる
        for (const auto& file : files)
        {
            const auto type = AssetMetadata::GetType(file);
            if (type == AssetType::None)
            {
                if (ToLowerAscii(PathToUtf8(file.extension())) == ".meta")
                {
                    auto asset = file;
                    asset.replace_extension();
                    if (AssetMetadata::GetType(asset) != AssetType::None && !wasCopied(asset))
                        return reject("metadata has no Asset in the drop: " + PathToUtf8(file));
                }
                continue;
            }

            const auto path = PathToUtf8(file.lexically_relative(root));
            if (m_database.FindByPath(path))
                return reject("already registered: " + path);
            AssetInfo info;
            std::string error;
            const auto meta = AssetMetadata::MetadataPath(file);
            if (wasCopied(meta))
            {
                if (!AssetMetadata::Read(file, info, error))
                    return reject(error);
            }
            else
            {
                info = { AssetMetadata::GenerateGuid(), type, path };
                if (!AssetMetadata::Write(file, info, error))
                    return reject(error);
                written.push_back(meta);
            }
            if (!m_database.RegisterFile(path))
                return reject("could not register " + path);
            registered.push_back(info.m_guid);
        }

        // 対応する Prefab と .meta を同時にコピーした素材は既に展開されている
        for (const auto& file : files)
        {
            if (!ModelImporter::IsSource(file))
                continue;
            const auto output = file.parent_path() / file.stem();
            auto prefab = output / file.stem();
            prefab += L".prefab";
            if (wasCopied(prefab) && wasCopied(AssetMetadata::MetadataPath(prefab)))
                continue;
            if (!ModelImporter::Import(file, m_database, &registered))
                return reject(PathToUtf8(file));
            written.push_back(output);
        }

        m_foldersDirty = true;
        return EditorCommandResult::Applied;
    }
}
