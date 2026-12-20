/*=============================================================================

 File   : GameBuildController.cpp
 Desc   : Editor から Game プロジェクトをビルドし、成果物の最新判定と比較を行う。

------------------------------------------------------------------------------

 Date   : 2026/12/20
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Editor/GameBuildController.h"

#include <shlobj.h>

#include <algorithm>
#include <array>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include "Log/Logger.h"
#include "Utility/Include/StringUtils.h"

namespace Hestia
{
    namespace
    {
        // 検証ツールと同じ VS 18 の C++ ツールの MSBuild を PC ごとに探す。見つからなければ空
        std::filesystem::path FindMSBuild()
        {
            PWSTR folder = nullptr;
            if (FAILED(SHGetKnownFolderPath(FOLDERID_ProgramFilesX86, 0, nullptr, &folder)))
                return {};
            const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> ownedFolder(folder, CoTaskMemFree);
            const auto vswhere = std::filesystem::path(folder) / L"Microsoft Visual Studio/Installer/vswhere.exe";

            // vswhere の標準出力だけをパイプで受け取る
            SECURITY_ATTRIBUTES attributes{ sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE };
            HANDLE reader = nullptr;
            HANDLE writer = nullptr;
            if (!CreatePipe(&reader, &writer, &attributes, 0))
                return {};
            using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;
            Handle readEnd(reader, CloseHandle);
            Handle writeEnd(writer, CloseHandle);
            if (!SetHandleInformation(reader, HANDLE_FLAG_INHERIT, 0))
                return {};

            const auto nullFile = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                &attributes, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (nullFile == INVALID_HANDLE_VALUE)
                return {};
            Handle nullStream(nullFile, CloseHandle);

            STARTUPINFOW startup{ sizeof(STARTUPINFOW) };
            startup.dwFlags = STARTF_USESTDHANDLES;
            startup.hStdInput = nullFile;
            startup.hStdOutput = writer;
            startup.hStdError = nullFile;
            PROCESS_INFORMATION process{};
            std::wstring command = L"vswhere.exe -utf8 -latest -products * -version [18.0,19.0) "
                L"-requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 "
                L"-find MSBuild\\Current\\Bin\\MSBuild.exe";
            if (!CreateProcessW(vswhere.c_str(), command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                nullptr, nullptr, &startup, &process))
                return {};
            Handle child(process.hProcess, CloseHandle);
            CloseHandle(process.hThread);
            writeEnd.reset();

            std::string output;
            char buffer[1024];
            DWORD size = 0;
            while (ReadFile(reader, buffer, sizeof(buffer), &size, nullptr) && size != 0)
                output.append(buffer, size);

            // -latest の一件だけを受け取り、行末を除いて実行ファイル名として使う
            const auto line = std::string_view(output).substr(0, output.find_first_of("\r\n"));
            return PathFromUtf8(line);
        }
    }

    void GameBuildController::Initialize(const std::filesystem::path& sdkRoot, const std::filesystem::path& gameProjectRoot,
        const std::filesystem::path& executableDirectory)
    {
        m_sdkRoot = sdkRoot;
        m_gameProjectRoot = gameProjectRoot;
        m_executableDirectory = executableDirectory;

        // 配布版では Game プロジェクトを同梱せず、配置済みの DLL で再生する
        std::error_code error;
        m_canBuild = std::filesystem::is_regular_file(m_gameProjectRoot / L"Game/Game.vcxproj", error);
    }

    void GameBuildController::Finalize()
    {
        // ビルドの出力先は raw DLL。Editor 終了時は完了待ちをせず、プロセスの借用だけを終える
        if (m_process)
            CloseHandle(std::exchange(m_process, nullptr));
    }

    bool GameBuildController::IsCurrent() const
    {
        // 記録の形式を読み書きするのは GameCodeGenerator だけにし、ここでは照合を依頼する
        const auto generator = m_sdkRoot / L"Tools/GameCodeGenerator/GameCodeGenerator.exe";
        const auto binary = m_executableDirectory / L"Game_raw.dll";
        std::wstring command = L"\"" + generator.wstring() + L"\" --check-build \"" + binary.wstring() + L"\"";
        STARTUPINFOW startup{ sizeof(STARTUPINFOW) };
        PROCESS_INFORMATION process{};
        if (!CreateProcessW(generator.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
            nullptr, nullptr, &startup, &process))
            return false;
        CloseHandle(process.hThread);

        // 照会が遅い場合は描画を待たせ続けず、通常のビルドに委ねる
        DWORD result = 0;
        const bool current = WaitForSingleObject(process.hProcess, 250) == WAIT_OBJECT_0 &&
            GetExitCodeProcess(process.hProcess, &result) && result == 0;
        CloseHandle(process.hProcess);
        return current;
    }

    bool GameBuildController::Start()
    {
        assert(m_process == nullptr);

        // プロジェクト単体の増分ビルドで、実行中の DLL や SDK バイナリには触れない
        const auto msbuild = FindMSBuild();
        const auto project = m_gameProjectRoot / L"Game/Game.vcxproj";
        const auto logDirectory = m_gameProjectRoot / L"Build";
        std::error_code error;
        if (msbuild.empty() || !std::filesystem::is_regular_file(project, error) || error)
        {
            Logger::Error("Could not locate MSBuild or the Game project: " + PathToUtf8(project));
            return false;
        }
        std::filesystem::create_directories(logDirectory, error);
        if (error)
        {
            Logger::Error("Could not prepare the Game build log: " + error.message());
            return false;
        }

        // 描画を止めないよう、別プロセスで起動して完了は Poll で確認する
        std::wstring command = L"\"" + msbuild.wstring() + L"\" \"" + project.wstring() + L"\""
            L" /t:Build /m /nr:false /nologo /p:Configuration=Editor /p:Platform=x64"
            L" /p:BuildProjectReferences=false /p:HestiaEditorReload=true"
            L" /flp:LogFile=EditorGameBuild.log;Verbosity=normal;Encoding=UTF-8"
            L" /bl:EditorGameBuild.binlog";
        STARTUPINFOW startup{ sizeof(STARTUPINFOW) };
        PROCESS_INFORMATION process{};
        if (!CreateProcessW(msbuild.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
            nullptr, logDirectory.c_str(), &startup, &process))
        {
            Logger::Error("Could not start MSBuild (Win32 " + std::to_string(GetLastError()) + ")");
            return false;
        }
        CloseHandle(process.hThread);
        m_process = process.hProcess;
        return true;
    }

    std::optional<bool> GameBuildController::Poll()
    {
        assert(m_process != nullptr);

        // 描画を止めずにプロセス終了を確認する
        const auto wait = WaitForSingleObject(m_process, 0);
        if (wait == WAIT_TIMEOUT)
            return std::nullopt;
        DWORD exitCode = 0;
        const bool built = wait == WAIT_OBJECT_0 && GetExitCodeProcess(m_process, &exitCode) && exitCode == 0;
        CloseHandle(std::exchange(m_process, nullptr));

        if (!built)
            Logger::Error("Game build failed. Log: " + PathToUtf8(m_gameProjectRoot / L"Build/EditorGameBuild.log"));
        return built;
    }

    std::optional<bool> GameBuildController::HasDllChanges() const
    {
        // 比較はロード中にも可能。読み取り失敗では現在の Runtime を手放さない
        const auto raw = m_executableDirectory / L"Game_raw.dll";
        const auto active = m_executableDirectory / L"Game.dll";
        std::error_code error;
        const auto rawSize = std::filesystem::file_size(raw, error);
        if (error)
            return std::nullopt;
        if (!std::filesystem::exists(active, error))
            return error ? std::nullopt : std::optional{ true };
        const auto activeSize = std::filesystem::file_size(active, error);
        if (error)
            return std::nullopt;
        if (rawSize != activeSize)
            return true;

        // 同じサイズなら中身を先頭から比べる
        std::ifstream source(raw, std::ios::binary);
        std::ifstream loaded(active, std::ios::binary);
        if (!source || !loaded)
            return std::nullopt;
        std::array<char, 65536> sourceBytes;
        std::array<char, 65536> loadedBytes;
        for (auto remaining = rawSize; remaining > 0;)
        {
            const auto count = std::min<std::uintmax_t>(remaining, sourceBytes.size());
            if (!source.read(sourceBytes.data(), count) || !loaded.read(loadedBytes.data(), count))
                return std::nullopt;
            if (!std::equal(sourceBytes.begin(), sourceBytes.begin() + count, loadedBytes.begin()))
                return true;
            remaining -= count;
        }
        return false;
    }
}
