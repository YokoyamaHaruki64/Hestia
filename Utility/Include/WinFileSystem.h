/*=============================================================================

 File   : WinFileSystem.h
 Desc   : Windowsのファイル選択ダイアログとファイル操作を提供する。

------------------------------------------------------------------------------

 Date   : 2026/12/04
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _WIN_FILE_SYSTEM_H_
#define _WIN_FILE_SYSTEM_H_

#include "WindowsHeaders.h"

#include <filesystem>
#include <iosfwd>
#include <span>
#include <string_view>
#include <vector>

namespace Hestia
{
    /// @brief Windows のファイル選択とパス操作を提供する。
    class WinFileSystem
    {
    public:
        enum class DialogMode
        {
            OpenFile,
            SaveFile
        };

        enum class DeleteMode
        {
            Recycle,
            EmptyFolderOnly
        };

        using ErrorReporter = void (*)(std::string_view message);
        using FileWriter = bool (*)(std::ostream& output, const void* context);

        /// @brief ダイアログの親ウィンドウを借用し、UTF-8 のエラー通知先を登録する。
        /// @param owner ファイル操作のみを使うツールでは nullptr。
        static void Init(HWND owner, ErrorReporter reportError) noexcept;

        /// @brief 開く・保存ダイアログを表示し、選択した絶対パスを返す。
        /// @param extensions 先頭のドットを含まない拡張子の一覧。
        /// @return 選択した場合に true。キャンセル・失敗時は選択結果を更新しない。
        static bool ShowDialog(DialogMode mode, const std::filesystem::path& initialDirectory,
            std::span<const wchar_t* const> extensions, std::filesystem::path& selectedPath);

        /// @brief root 配下のフォルダを再帰的に列挙し、root からの相対パスを返す。
        /// @return 列挙に成功した場合に true。失敗時は出力を更新しない。
        static bool ListDirectories(const std::filesystem::path& root,
            std::vector<std::filesystem::path>& directories);

        /// @brief ファイルまたはフォルダが存在するかを確認する。
        /// @return 確認できた場合に true。存在の有無は exists に返し、失敗時は更新しない。
        static bool ExistsItem(const std::filesystem::path& path, bool& exists);

        /// @brief 必要な親階層を含めてフォルダを作成する。既存のフォルダも成功とする。
        static bool CreateFolder(const std::filesystem::path& path);

        /// @brief 指定した項目をゴミ箱へ移すか、空フォルダだけを削除する。
        static bool DeleteItem(const std::filesystem::path& path, DeleteMode mode = DeleteMode::Recycle);

        /// @brief ファイルやフォルダ一式を別のパスへコピーする。既存のコピー先との衝突は失敗とする。
        static bool CopyItem(const std::filesystem::path& from, const std::filesystem::path& to);

        /// @brief ファイルまたはフォルダを移動する。別の既存項目との衝突は失敗とする。
        static bool MoveItem(const std::filesystem::path& from, const std::filesystem::path& to);

        /// @brief 同じ親フォルダ内で改名する。newName は拡張子を含む項目名。
        static bool RenameItem(const std::filesystem::path& path, const std::filesystem::path& newName);

        /// @brief Explorer でファイルを選択するか、指定のフォルダを開く。
        static bool ShowInExplorer(const std::filesystem::path& path);

        /// @brief 一時ファイルに同期で書き込み、成功後に保存先へ反映する。
        /// @param replaceExisting true の場合は既存ファイルとの置き換えを許す。
        /// @param writer データを書き込む関数。成功時に true を返す。
        /// @param context writer が呼び出し中に借用するデータ。
        static bool WriteFile(const std::filesystem::path& path, bool replaceExisting,
            FileWriter writer, const void* context);

    private:
        // static 関数だけを提供するため生成を禁止する
        WinFileSystem() = delete;
    };
}

#endif // _WIN_FILE_SYSTEM_H_
