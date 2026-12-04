/*=============================================================================

 File   : AssetBrowserCommands.cpp
 Desc   : Asset Browser のコピー・改名・移動を一件ずつ確定する。

------------------------------------------------------------------------------

 Date   : 2026/12/04
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Editor/AssetBrowserCommands.h"

#include <algorithm>
#include <ranges>
#include <unordered_set>

#include "Asset/AssetDB.h"
#include "Asset/ModelImporter.h"
#include "Log/Logger.h"
#include "Utility/Include/StringUtils.h"
#include "Utility/Include/WinFileSystem.h"

namespace Hestia
{
    namespace
    {
        std::filesystem::path MetadataPath(std::filesystem::path path)
        {
            path += L".meta";
            return path;
        }
    }

    CreateFolderCmd::CreateFolderCmd(AssetDB& database, std::string path, bool& foldersDirty)
        : m_database(database), m_path(std::move(path)), m_foldersDirty(foldersDirty)
    {
    }

    EditorCommandResult CreateFolderCmd::Execute()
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

    EditorCommandResult CreateFolderCmd::Redo()
    {
        return Execute();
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
        if (!WinFileSystem::MoveItem(MetadataPath(source), MetadataPath(target)))
        {
            if (!WinFileSystem::MoveItem(target, source))
                Logger::Error("Could not restore Asset after a metadata move failure: " + from);
            return EditorCommandResult::Rejected;
        }
        if (m_database.UpdatePath(m_guid, to))
            return EditorCommandResult::Applied;

        const bool restoredMetadata = WinFileSystem::MoveItem(MetadataPath(target), MetadataPath(source));
        const bool restoredSource = WinFileSystem::MoveItem(target, source);
        if (!restoredMetadata || !restoredSource)
            Logger::Error("Could not restore Asset after an index update failure: " + from);
        return EditorCommandResult::Rejected;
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
                const auto meta = MetadataPath(source);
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
            const auto meta = MetadataPath(file);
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
            if (wasCopied(prefab) && wasCopied(MetadataPath(prefab)))
                continue;
            if (!ModelImporter::Import(file, m_database, &registered))
                return reject(PathToUtf8(file));
            written.push_back(output);
        }

        m_foldersDirty = true;
        return EditorCommandResult::Applied;
    }
}
