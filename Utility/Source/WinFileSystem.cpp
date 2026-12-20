/*=============================================================================

 File   : WinFileSystem.cpp
 Desc   : Windows のファイル操作とファイルの書き出しを扱う。

------------------------------------------------------------------------------

 Date   : 2026/12/04
 Author : Yokoyama Haruki

=============================================================================*/

#include "WinFileSystem.h"
#include "StringUtils.h"

#include <atomic>
#include <fstream>
#include <memory>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <system_error>
#include <wrl/client.h>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "uuid.lib")

namespace Hestia
{
    namespace
    {
        HWND s_owner = nullptr;                                     // ダイアログと Shell 操作の親ウィンドウ。非所有
        WinFileSystem::ErrorReporter s_reportError = nullptr;       // null なら失敗を通知しない

        // 操作名・パス・理由を UTF-8 で通知し、呼び出し元へ返す false を作る
        bool Report(std::string_view operation, const std::filesystem::path& path, std::string_view reason)
        {
            if (s_reportError)
                s_reportError(std::string(operation) + " '" + PathToUtf8(path) + "': " + std::string(reason));
            return false;
        }

        // Win32 エラーコードや HRESULT を説明文に変換して通知する
        bool ReportWindows(std::string_view operation, const std::filesystem::path& path, DWORD code)
        {
            const std::error_code error(static_cast<int>(code), std::system_category());
            return Report(operation, path, error.message() + " (" + std::to_string(code) + ")");
        }
    }

    void WinFileSystem::Init(HWND owner, ErrorReporter reportError) noexcept
    {
        s_owner = owner;
        s_reportError = reportError;
    }

    bool WinFileSystem::ShowDialog(DialogMode mode, const std::filesystem::path& initialDirectory,
        std::span<const wchar_t* const> extensions, std::filesystem::path& selectedPath)
    {
        // Shell の絶対パスと拡張子フィルターを準備する
        std::error_code error;
        const auto directory = std::filesystem::absolute(initialDirectory, error).lexically_normal();
        if (error)
            return Report("File dialog", initialDirectory, error.message());

        std::wstring pattern;
        for (const auto* extension : extensions)
        {
            if (!pattern.empty())
                pattern += L';';
            pattern += L"*.";
            pattern += extension;
        }

        // 保存ダイアログの既定の上書き確認を維持する
        using Microsoft::WRL::ComPtr;
        ComPtr<IFileDialog> dialog;
        ComPtr<IShellItem> folder;
        const bool save = mode == DialogMode::SaveFile;
        auto result = CoCreateInstance(save ? CLSID_FileSaveDialog : CLSID_FileOpenDialog,
            nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog));
        FILEOPENDIALOGOPTIONS options{};
        const COMDLG_FILTERSPEC filter{ pattern.c_str(), pattern.c_str() };
        if (FAILED(result) || FAILED(result = dialog->GetOptions(&options)) ||
            FAILED(result = dialog->SetOptions(options | FOS_FORCEFILESYSTEM |
                (save && !extensions.empty() ? FOS_STRICTFILETYPES : 0))) ||
            (!extensions.empty() && (FAILED(result = dialog->SetFileTypes(1, &filter)) ||
                FAILED(result = dialog->SetDefaultExtension(extensions.front())))) ||
            FAILED(result = SHCreateItemFromParsingName(directory.c_str(), nullptr, IID_PPV_ARGS(&folder))) ||
            FAILED(result = dialog->SetFolder(folder.Get())))
            return ReportWindows("Prepare file dialog", directory, result);

        // キャンセル時は呼び出し側の選択結果に触れない
        result = dialog->Show(s_owner);
        if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED))
            return false;
        ComPtr<IShellItem> selected;
        PWSTR path = nullptr;
        if (FAILED(result) || FAILED(result = dialog->GetResult(&selected)) ||
            FAILED(result = selected->GetDisplayName(SIGDN_FILESYSPATH, &path)))
            return ReportWindows("Select file", directory, result);

        const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> ownedPath(path, CoTaskMemFree);
        selectedPath = ownedPath.get();
        return true;
    }

    bool WinFileSystem::ListDirectories(const std::filesystem::path& root,
        std::vector<std::filesystem::path>& directories)
    {
        // 走査が完了した時点で一覧を入れ替える
        std::vector<std::filesystem::path> found;
        std::error_code error;
        std::filesystem::recursive_directory_iterator item(root, error), end;
        for (; !error && item != end; item.increment(error))
        {
            if (item->is_directory(error))
                found.push_back(item->path().lexically_relative(root));
            if (error)
                break;
        }
        if (error)
            return Report("List directories", root, error.message());
        directories = std::move(found);
        return true;
    }

    bool WinFileSystem::ExistsItem(const std::filesystem::path& path, bool& exists)
    {
        std::error_code error;
        const bool found = std::filesystem::exists(path, error);
        if (error)
            return Report("Check path", path, error.message());
        exists = found;
        return true;
    }

    bool WinFileSystem::CreateFolder(const std::filesystem::path& path)
    {
        std::error_code error;
        std::filesystem::create_directories(path, error);
        return !error || Report("Create directory", path, error.message());
    }

    bool WinFileSystem::DeleteItem(const std::filesystem::path& path, DeleteMode mode)
    {
        // フォルダ作成の Undo は、ファイルや中身が追加されたフォルダを保護する
        if (mode == DeleteMode::EmptyFolderOnly)
            return RemoveDirectoryW(path.c_str()) || ReportWindows("Remove empty directory", path, GetLastError());

        // Shell にゴミ箱への移動を依頼し、中断も失敗として扱う
        using Microsoft::WRL::ComPtr;
        ComPtr<IFileOperation> operation;
        ComPtr<IShellItem> item;
        BOOL aborted = FALSE;
        std::error_code error;
        const auto absolute = std::filesystem::absolute(path, error).lexically_normal();
        if (error)
            return Report("Move to Recycle Bin", path, error.message());
        auto result = CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&operation));
        if (FAILED(result) || FAILED(result = operation->SetOwnerWindow(s_owner)) ||
            FAILED(result = operation->SetOperationFlags(FOFX_RECYCLEONDELETE | FOF_NOCONFIRMATION |
                FOF_NOERRORUI | FOF_SILENT)) ||
            FAILED(result = SHCreateItemFromParsingName(absolute.c_str(), nullptr, IID_PPV_ARGS(&item))) ||
            FAILED(result = operation->DeleteItem(item.Get(), nullptr)) ||
            FAILED(result = operation->PerformOperations()) ||
            FAILED(result = operation->GetAnyOperationsAborted(&aborted)))
            return ReportWindows("Move to Recycle Bin", path, result);
        return !aborted || ReportWindows("Move to Recycle Bin", path, ERROR_CANCELLED);
    }

    bool WinFileSystem::CopyItem(const std::filesystem::path& from, const std::filesystem::path& to)
    {
        // ファイルとフォルダで、失敗時に片付ける範囲が異なるため処理を分ける
        std::error_code error;
        const bool directory = std::filesystem::is_directory(from, error);
        if (error)
            return Report("Read copy source", from, error.message());
        if (!directory)
        {
            // 新規のコピー先を確保し、コピー失敗時に消せるのはこのファイルだけとする
            const auto target = CreateFileW(to.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                FILE_ATTRIBUTE_NORMAL, nullptr);
            if (target == INVALID_HANDLE_VALUE)
                return ReportWindows("Create copy destination", to, GetLastError());
            CloseHandle(target);
            if (CopyFileW(from.c_str(), to.c_str(), FALSE))
                return true;

            ReportWindows("Copy file", to, GetLastError());
            if (!DeleteFileW(to.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND)
                ReportWindows("Clean up file copy", to, GetLastError());
            return false;
        }

        // Explorer で親フォルダを選んでその配下へ落とすと、コピーが自分を含んでしまう
        auto parent = std::filesystem::absolute(to, error).parent_path();
        while (!error && !parent.empty())
        {
            if (std::filesystem::equivalent(from, parent, error))
                return Report("Copy directory", to, "destination is inside the source directory");
            const auto next = parent.parent_path();
            if (next == parent)
                break;
            parent = next;
        }
        if (error)
            return Report("Check directory destination", to, error.message());

        // 新規フォルダを先に確保し、途中で失敗したときはこのコピーの出力だけを片付ける
        if (!CreateDirectoryW(to.c_str(), nullptr))
            return ReportWindows("Create copy destination", to, GetLastError());
        std::filesystem::copy(from, to,
            std::filesystem::copy_options::recursive | std::filesystem::copy_options::copy_symlinks, error);
        if (!error)
            return true;

        Report("Copy directory", to, error.message());
        std::filesystem::remove_all(to, error);
        if (error)
            Report("Clean up directory copy", to, error.message());
        return false;
    }

    bool WinFileSystem::MoveItem(const std::filesystem::path& from, const std::filesystem::path& to)
    {
        return MoveFileExW(from.c_str(), to.c_str(), 0) ||
            ReportWindows("Move item", to, GetLastError());
    }

    bool WinFileSystem::RenameItem(const std::filesystem::path& path, const std::filesystem::path& newName)
    {
        if (!newName.has_filename() || newName != newName.filename() || newName == L"." || newName == L"..")
            return Report("Rename item", path, "expected a single item name");
        return MoveItem(path, path.parent_path() / newName);
    }

    bool WinFileSystem::ShowInExplorer(const std::filesystem::path& path)
    {
        // フォルダは開き、ファイルは親フォルダで選択する
        std::error_code error;
        const auto absolute = std::filesystem::absolute(path, error).lexically_normal();
        if (error)
            return Report("Show in Explorer", path, error.message());
        if (std::filesystem::is_directory(absolute, error))
        {
            SHELLEXECUTEINFOW execute{ sizeof(execute) };
            execute.fMask = SEE_MASK_FLAG_NO_UI;
            execute.hwnd = s_owner;
            execute.lpFile = absolute.c_str();
            execute.nShow = SW_SHOWNORMAL;
            return ShellExecuteExW(&execute) || ReportWindows("Open folder", path, GetLastError());
        }
        // ファイルは親フォルダを開いて選択する
        PIDLIST_ABSOLUTE item = nullptr;
        auto result = SHParseDisplayName(absolute.c_str(), nullptr, &item, 0, nullptr);
        const std::unique_ptr<ITEMIDLIST, decltype(&CoTaskMemFree)> ownedItem(static_cast<ITEMIDLIST*>(item), CoTaskMemFree);
        if (SUCCEEDED(result))
            result = SHOpenFolderAndSelectItems(item, 0, nullptr, 0);
        return SUCCEEDED(result) || ReportWindows("Select file in Explorer", path, result);
    }

    bool WinFileSystem::WriteFile(const std::filesystem::path& path, bool replaceExisting,
        FileWriter writer, const void* context)
    {
        // 保存先の親フォルダを用意する
        if (path.has_parent_path() && !CreateFolder(path.parent_path()))
            return false;

        // 同じフォルダへの一時書き込みに失敗しても、既存の保存先を変更しない
        static std::atomic_uint sequence{ 0 };     // 同じプロセス内の並行書き込みでも一時ファイル名を分ける
        auto temporary = path;
        temporary += L"." + std::to_wstring(GetCurrentProcessId()) + L"." +
            std::to_wstring(sequence.fetch_add(1, std::memory_order_relaxed)) + L".tmp";
        std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
        if (!file)
            return Report("Open temporary file", temporary, std::generic_category().message(errno));
        const bool written = writer(file, context);
        file.close();

        // stream の終了まで成功してからファイル名を確定する
        if (written && file)
        {
            if (MoveFileExW(temporary.c_str(), path.c_str(), replaceExisting ? MOVEFILE_REPLACE_EXISTING : 0))
                return true;
            ReportWindows("Publish file", path, GetLastError());
        }
        else
            Report("Write temporary file", temporary, "stream write or close failed");

        // 失敗した一時ファイルを片付ける
        std::error_code error;
        std::filesystem::remove(temporary, error);
        if (error)
            Report("Clean up temporary file", temporary, error.message());
        return false;
    }
}
