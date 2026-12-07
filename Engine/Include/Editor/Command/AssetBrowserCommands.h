/*=============================================================================

 File   : AssetBrowserCommands.h
 Desc   : Asset Browser のファイルとフォルダの操作を扱う

------------------------------------------------------------------------------

 Date   : 2026/12/06
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _ASSET_BROWSER_COMMANDS_H_
#define _ASSET_BROWSER_COMMANDS_H_

#include <filesystem>
#include <string>
#include <vector>

#include "API/AssetTypes.h"
#include "Editor/Command/IEditorCommand.h"

namespace Hestia
{
    class AssetDB;

    /// @brief 新規フォルダを作り、空の間だけ Undo で取り除く。
    class CreateFolderCmd final : public IEditorCommand
    {
    public:
        /// @param created 指定時は初回の作成成功を通知する。Redo では使わない。
        CreateFolderCmd(AssetDB& database, std::string path, bool& foldersDirty, std::string* created = nullptr);
        EditorCommandResult Execute() override;
        EditorCommandResult Undo() override;
        EditorCommandResult Redo() override;

    private:
        AssetDB& m_database;
        std::string m_path;
        bool& m_foldersDirty;
        std::string* m_created;
    };

    /// @brief Asset と .meta を同時に移動し、GUID を保ったまま索引を更新する。
    class MoveAssetItemCmd final : public IEditorCommand
    {
    public:
        MoveAssetItemCmd(AssetDB& database, AssetGuid guid, std::string from, std::string to);
        EditorCommandResult Execute() override;
        EditorCommandResult Undo() override;
        EditorCommandResult Redo() override;

    private:
        EditorCommandResult Move(const std::string& from, const std::string& to);

        AssetDB& m_database;
        AssetGuid m_guid;
        std::string m_from;
        std::string m_to;
    };

    /// @brief フォルダを改名し、その配下の Asset のパスも更新する。
    class RenameFolderCmd final : public IEditorCommand
    {
    public:
        RenameFolderCmd(AssetDB& database, std::string from, std::string to, bool& foldersDirty);
        EditorCommandResult Execute() override;
        EditorCommandResult Undo() override;
        EditorCommandResult Redo() override;

    private:
        EditorCommandResult Rename(const std::string& from, const std::string& to);

        AssetDB& m_database;
        std::string m_from;
        std::string m_to;
        bool& m_foldersDirty;
    };

    /// @brief 確認済みの Asset またはフォルダをゴミ箱へ移す。
    class DeleteAssetItemCmd final : public IEditorCommand
    {
    public:
        DeleteAssetItemCmd(AssetDB& database, AssetGuid guid, std::string path, bool& foldersDirty);
        EditorCommandResult Execute() override;
        EditorCommandResult Undo() override { return EditorCommandResult::Rejected; }
        EditorCommandResult Redo() override { return EditorCommandResult::Rejected; }
        bool CanUndo() const noexcept override { return false; }

    private:
        AssetDB& m_database;
        AssetGuid m_guid;
        std::string m_path;
        bool& m_foldersDirty;
    };

    /// @brief 一回の Explorer ドロップをコピーし、正規 Asset とモデルの展開結果を登録する。
    class DropItemCmd final : public IEditorCommand
    {
    public:
        DropItemCmd(AssetDB& database, std::vector<std::filesystem::path> sources, std::string directory,
            bool& foldersDirty);
        EditorCommandResult Execute() override;
        EditorCommandResult Undo() override { return EditorCommandResult::Rejected; }
        EditorCommandResult Redo() override { return EditorCommandResult::Rejected; }
        bool CanUndo() const noexcept override { return false; }

    private:
        AssetDB& m_database;
        std::vector<std::filesystem::path> m_sources;
        std::string m_directory;
        bool& m_foldersDirty;
    };
}

#endif // _ASSET_BROWSER_COMMANDS_H_
