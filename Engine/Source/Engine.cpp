/*=============================================================================

 File   : Engine.cpp
 Desc   : Engine の初期化、終了、通知・更新処理を実装する。

------------------------------------------------------------------------------

 Date   : 2026/10/06
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Engine.h"
#include "Editor/Profiler.h"

#include <filesystem>
#include <fstream>

#include "API/SceneAPI.h"
#include "Graphics/Camera.h"
#include "Input/InputSystem.h"
#include "Scene/SceneSystem.h"
#include "Utility/Include/StringUtils.h"

#if HESTIA_EDITOR
#include "Asset/ModelImporter.h"
#include <shlobj.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <memory>
#include <span>
#include <utility>
#endif

namespace Hestia
{
    namespace
    {
        std::filesystem::path GetExecutableDirectory()
        {
            // 長い実行ファイルパスでも設定と Game.dll の配置を基準にできるようにする
            std::wstring executablePath(MAX_PATH, L'\0');
            for (;;)
            {
                const DWORD length = GetModuleFileNameW(nullptr, executablePath.data(),
                    static_cast<DWORD>(executablePath.size()));
                if (length == 0)
                    return {};
                if (length < executablePath.size())
                {
                    executablePath.resize(length);
                    return std::filesystem::path(executablePath).parent_path();
                }
                executablePath.resize(executablePath.size() * 2);
            }
        }

#if HESTIA_EDITOR
        constexpr const wchar_t* SCENE_EXTENSIONS[] = { L"scene" };
        constexpr const wchar_t* MODEL_EXTENSIONS[] = { L"fbx", L"obj", L"gltf", L"glb" };

        std::filesystem::path FindEditorMSBuild()
        {
            // 検証ツールと同じ VS 18 の C++ ツールを PC ごとに探す
            PWSTR folder = nullptr;
            if (FAILED(SHGetKnownFolderPath(FOLDERID_ProgramFilesX86, 0, nullptr, &folder)))
                return {};
            const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> ownedFolder(folder, CoTaskMemFree);
            const auto vswhere = std::filesystem::path(folder) / L"Microsoft Visual Studio/Installer/vswhere.exe";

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

        bool IsGameBuildCurrent(const std::filesystem::path& sdkRoot, const std::filesystem::path& binary)
        {
            const auto generator = sdkRoot / L"Tools/GameCodeGenerator/GameCodeGenerator.exe";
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

        std::optional<bool> HasDllChanges(const std::filesystem::path& raw, const std::filesystem::path& active)
        {
            // 比較はロード中にも可能。読み取り失敗では現在の Runtime を手放さない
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

        std::string ShowFileDialog(HWND owner, REFCLSID dialogClass, const std::filesystem::path& root,
            std::span<const wchar_t* const> extensions)
        {
            // フィルターと初期フォルダを用意し、選択結果はこのルートに対する相対パスで返す
            std::error_code error;
            const auto directory = std::filesystem::weakly_canonical(root, error);
            if (error || !directory.is_absolute() || extensions.empty())
            {
                Logger::Warning("Could not resolve the file dialog root or extensions");
                return {};
            }
            std::wstring pattern;
            for (const auto* extension : extensions)
            {
                if (!pattern.empty())
                    pattern += L';';
                pattern += L"*.";
                pattern += extension;
            }

            // 開く・保存それぞれの既定オプションを保ち、保存では拡張子をフィルターに限定する
            Microsoft::WRL::ComPtr<IFileDialog> dialog;
            Microsoft::WRL::ComPtr<IShellItem> folder;
            FILEOPENDIALOGOPTIONS options{};
            const auto saveOptions = IsEqualCLSID(dialogClass, CLSID_FileSaveDialog) ? FOS_STRICTFILETYPES : 0;
            const COMDLG_FILTERSPEC filter{ pattern.c_str(), pattern.c_str() };
            if (FAILED(CoCreateInstance(dialogClass, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))) ||
                FAILED(dialog->GetOptions(&options)) ||
                FAILED(dialog->SetOptions(options | FOS_FORCEFILESYSTEM | saveOptions)) ||
                FAILED(dialog->SetFileTypes(1, &filter)) ||
                FAILED(dialog->SetDefaultExtension(extensions.front())) ||
                FAILED(SHCreateItemFromParsingName(directory.c_str(), nullptr, IID_PPV_ARGS(&folder))) ||
                FAILED(dialog->SetFolder(folder.Get())))
            {
                Logger::Warning("Could not prepare the file dialog");
                return {};
            }
            const auto result = dialog->Show(owner);
            if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED))
                return {};
            if (FAILED(result))
            {
                Logger::Warning("Could not open the file dialog");
                return {};
            }

            // ダイアログでルート外へ移動しても、選択結果は既存の相対パス契約に収める
            Microsoft::WRL::ComPtr<IShellItem> selected;
            PWSTR path = nullptr;
            if (FAILED(dialog->GetResult(&selected)) || FAILED(selected->GetDisplayName(SIGDN_FILESYSPATH, &path)))
            {
                Logger::Warning("Could not retrieve the file dialog path");
                return {};
            }
            const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> ownedPath(path, CoTaskMemFree);
            const auto relative = std::filesystem::relative(std::filesystem::path(ownedPath.get()), directory, error);
            if (error || relative.empty() || relative.has_root_path() || *relative.begin() == L"..")
            {
                Logger::Warning("Choose a file inside the file dialog root");
                return {};
            }
            return PathToUtf8(relative);
        }
#endif
    }

    Engine::~Engine()
    {
        Finalize();
    }

    bool Engine::Initialize(const ApplicationAPI& applicationAPI)
    {
        if (!m_log.Initialize())
            return false;

        m_logInitialized = true;
        m_applicationAPI = applicationAPI;

        // AssetDB と DXC が共有するルートを、System 初期化前に確定する
        const auto executableDirectory = GetExecutableDirectory();
        if (executableDirectory.empty())
        {
            Logger::Error("Could not resolve the executable directory");
            Finalize();
            return false;
        }
        if (!ReadRootPaths(executableDirectory))
        {
            Finalize();
            return false;
        }

        // GameRuntime が入力 API を使う前に、App の Window へマウス入力を登録する
        const HWND window = m_applicationAPI.GetWindowHandle();
        if (!InputSystem::Initialize(window))
        {
            Logger::Error("Could not register mouse Raw Input");
            Finalize();
            return false;
        }

        m_time.Initialize();
        m_timeInitialized = true;
#if HESTIA_EDITOR
        Profiler::Reset();
#endif

        // Window の表示後に、メニューと外枠を除いた最初のクライアント寸法を使う
        RECT client{};
        if (!GetClientRect(window, &client))
        {
            Logger::Error("Could not query the client area");
            Finalize();
            return false;
        }
#if HESTIA_EDITOR
        const bool graphicsReady = m_graphics.Initialize(window, client.right, client.bottom, &m_editor);
#else
        const bool graphicsReady = m_graphics.Initialize(window, client.right, client.bottom);
#endif
        if (!graphicsReady)
        {
            Finalize();
            return false;
        }
        m_graphicsInitialized = true;

#if HESTIA_EDITOR
        m_editor.SetLayoutPath(m_gameProjectRoot / "ProjectSettings" / "EditorLayout.ini");
        m_editorExecutableDirectory = executableDirectory;
#endif

        if (!m_assets.Initialize(&m_graphics, m_gameProjectRoot / "Assets", m_sdkRoot / "BuiltinAssets"))
        {
            Finalize();
            return false;
        }
        m_assetsInitialized = true;

        m_logAPI.Initialize(&m_log);
        m_timeAPI.Initialize(&m_time);
        m_timeAPIInitialized = true;
        m_assetAPI.Initialize(&m_assets);
        m_assetAPIInitialized = true;

        if (!m_ecs.Initialize())
        {
            Finalize();
            return false;
        }
        m_ecsInitialized = true;

        // Game の初期化と Facade の接続は、参照先の System が揃ってから行う
        if (!LoadGame(executableDirectory))
        {
            Finalize();
            return false;
        }

        // Camera を含まない Scene でも描画できるよう初回の行列を用意する
        GraphicsSystem::SetView(Matrix4x4_SIMD::LookAtLH(
            { 440.0f, 275.0f, -820.0f }, { 0.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }));
        GraphicsSystem::SetProj(CameraComponent{}.m_proj);

        // 起動 Scene の Entity と Script を最初の更新までに復元する
        if (!SceneSystem::LoadScene("Scenes/Startup.scene") ||
            !SceneSystem::CheckScene(m_assets.GetDatabase(), *m_gameRuntimeAPI, m_gameRuntime,
                nullptr, !HESTIA_EDITOR))
        {
            Finalize();
            return false;
        }

#if HESTIA_EDITOR
        // Scene の読み込みと保存は、メニューからフレーム末尾の処理を予約する
        const bool openRegistered = m_applicationAPI.RegisterMenuItem("File/OpenScene...", [](void* context)
        {
            const auto engine = static_cast<Engine*>(context);
            if (!engine->CanEditScene())
                return;
            const auto path = ShowFileDialog(engine->m_applicationAPI.GetWindowHandle(), CLSID_FileOpenDialog,
                engine->m_assets.GetDatabase().SourcePath("."), SCENE_EXTENSIONS);
            if (!path.empty())
                SceneSystem::LoadScene(path);
        }, this);
        const bool saveRegistered = m_applicationAPI.RegisterMenuItem("File/SaveScene", [](void* context)
        {
            const auto engine = static_cast<Engine*>(context);
            if (!engine->CanEditScene())
                return;
            const auto path = SceneSystem::GetCurrentScenePath();
            if (path.empty())
                engine->SaveSceneAs();
            else
                SceneSystem::SaveScene(path);
        }, this);
        const bool saveAsRegistered = m_applicationAPI.RegisterMenuItem("File/SaveSceneAs...", [](void* context)
        {
            const auto engine = static_cast<Engine*>(context);
            if (engine->CanEditScene())
                engine->SaveSceneAs();
        }, this);
        if (!openRegistered || !saveRegistered || !saveAsRegistered)
            Logger::Warning("Could not register Scene menu items");

        const bool importRegistered = m_applicationAPI.RegisterMenuItem("File/Import Model...", [](void* context)
        {
            const auto engine = static_cast<Engine*>(context);
            if (!engine->CanEditScene())
                return;
            auto& database = engine->m_assets.GetDatabase();
            const auto path = ShowFileDialog(engine->m_applicationAPI.GetWindowHandle(), CLSID_FileOpenDialog,
                database.SourcePath("."), MODEL_EXTENSIONS);
            if (!path.empty())
                ModelImporter::Import(database.SourcePath(path), database);
        }, this);
        if (!importRegistered)
            Logger::Warning("Could not register Import Model menu item");
#endif
        return true;
    }

    bool Engine::ReadRootPaths(const std::filesystem::path& executableDirectory)
    {
        // ビルドや配布が記録したリポジトリルートを読み、相対パスは設定の位置から解決する
        const auto filePath = executableDirectory / L"HestiaPaths.txt";
        std::ifstream file(filePath);
        std::string gameLine;
        std::string sdkLine;
        std::string extraLine;
        if (!std::getline(file, gameLine) || !std::getline(file, sdkLine) ||
            std::getline(file, extraLine) || file.bad())
        {
            Logger::Error("Expected two UTF-8 path lines in '" + PathToUtf8(filePath) + "'");
            return false;
        }

        if (gameLine.starts_with("\xEF\xBB\xBF"))
            gameLine.erase(0, 3);

        const auto resolve = [&](std::string_view line)
            {
                if (line.empty() || line.size() > 32767 * 4 || line.contains('\0') ||
                    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                        line.data(), static_cast<int>(line.size()), nullptr, 0) == 0)
                    return std::filesystem::path{};
                const auto root = PathFromUtf8(line);
                if (root.has_root_path() && !root.is_absolute())
                    return std::filesystem::path{};
                return (executableDirectory / root).lexically_normal();
            };

        m_gameProjectRoot = resolve(gameLine);
        m_sdkRoot = resolve(sdkLine);
        if (m_gameProjectRoot.empty() || m_sdkRoot.empty())
        {
            Logger::Error("Invalid game or SDK root in '" + PathToUtf8(filePath) + "'");
            return false;
        }

        return true;

    }

#if HESTIA_EDITOR
    bool Engine::CanEditScene() const noexcept
    {
        return m_editor.GetEditorState() == EditorState::Edit && !m_gameBuildProcess && m_gameRuntime;
    }

    bool Engine::SaveSceneAs()
    {
        const auto path = ShowFileDialog(m_applicationAPI.GetWindowHandle(), CLSID_FileSaveDialog,
            m_assets.GetDatabase().SourcePath("."), SCENE_EXTENSIONS);
        return !path.empty() && SceneSystem::SaveScene(path);
    }

    bool Engine::ProcessEditorRequests()
    {
        // ビルド中の要求は残さず、通常の Scene 切り替えも復元が済むまで保留する
        const auto request = m_editor.TakeAction();
        if (m_gameBuildProcess)
        {
            PollGameBuild();
            return true;
        }
        if (!request)
            return !m_gameRuntime;

        const auto state = m_editor.GetEditorState();
        if (const auto* target = std::get_if<EditorState>(&*request))
        {
            if (*target == state)
                return false;
            if (state == EditorState::Edit)
                return *target == EditorState::Play && StartGameBuild(EditorState::Play);
            if (*target == EditorState::Edit)
            {
                // Stop は同フレームにゲームが予約した切り替えより先に扱う
                if (RestoreEditorScene(EditorState::Edit))
                {
                    m_editScenePath.clear();
                    m_editor.SetStatus(EditorState::Edit, false);
                    m_editor.SetActionMessage({});
                }
                else
                    m_editor.SetActionMessage("Stop failed. See Engine log.");
                return true;
            }
            m_editor.SetStatus(*target, false);
            return false;
        }

        const auto action = std::get<EditorAction>(*request);
        if (action == EditorAction::Compile && state == EditorState::Edit)
            return StartGameBuild(EditorState::Edit);
        if (action == EditorAction::Step && state == EditorState::Pause)
            m_editorStep.Request();
        return false;
    }

    bool Engine::StartGameBuild(EditorState target)
    {
        // DLL の再接続に失敗したあとは、Script の実体がない World で元の保存を上書きしない
        std::string savedPath = m_editScenePath;
        if (m_gameRuntime)
        {
            const auto current = SceneSystem::GetCurrentScenePath();
            const bool saveRequested = current.empty() ? SaveSceneAs() : SceneSystem::SaveScene(current);
            if (!saveRequested)
                return false;
            if (!SceneSystem::SerializeScene())
            {
                m_editor.SetActionMessage("Scene save failed. See Engine log.");
                return false;
            }
            savedPath = SceneSystem::GetLastSavedScenePath();
        }

        // 最新の DLL が揃っていれば、Play は MSBuild を起動せずシーンを復元する
        if (target == EditorState::Play && IsGameBuildCurrent(m_sdkRoot, m_editorExecutableDirectory / L"Game_raw.dll"))
        {
            m_editScenePath = std::move(savedPath);
            CompleteGameBuild(target);
            return true;
        }

        // プロジェクト単体の増分ビルドで、実行中の DLL や SDK バイナリには触れない
        const auto msbuild = FindEditorMSBuild();
        const auto project = m_gameProjectRoot / L"Game/Game.vcxproj";
        const auto logDirectory = m_gameProjectRoot / L"Build";
        std::error_code error;
        if (msbuild.empty() || !std::filesystem::is_regular_file(project, error) || error)
        {
            Logger::Error("Could not locate MSBuild or the Game project: " + PathToUtf8(project));
            m_editor.SetActionMessage("Game build could not start. See Engine log.");
            return false;
        }
        std::filesystem::create_directories(logDirectory, error);
        if (error)
        {
            Logger::Error("Could not prepare the Game build log: " + error.message());
            m_editor.SetActionMessage("Game build could not start. See Engine log.");
            return false;
        }

        std::wstring command = L"\"" + msbuild.wstring() + L"\" \"" + project.wstring() + L"\""
            L" /t:Build /m /nr:false /nologo /p:Configuration=Editor /p:Platform=x64"
            L" /p:BuildProjectReferences=false /p:HestiaEditorReload=true"
            L" /flp:LogFile=EditorGameBuild.log;Verbosity=normal;Encoding=UTF-8";
        STARTUPINFOW startup{ sizeof(STARTUPINFOW) };
        PROCESS_INFORMATION process{};
        if (!CreateProcessW(msbuild.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
            nullptr, logDirectory.c_str(), &startup, &process))
        {
            const auto code = GetLastError();
            Logger::Error("Could not start MSBuild (Win32 " + std::to_string(code) + ")");
            m_editor.SetActionMessage("Game build could not start. See Engine log.");
            return false;
        }

        CloseHandle(process.hThread);
        m_gameBuildProcess = process.hProcess;
        m_gameBuildTarget = target;
        m_editScenePath = std::move(savedPath);
        m_editor.SetStatus(EditorState::Edit, true);
        m_editor.SetActionMessage({});
        return true;
    }

    void Engine::PollGameBuild()
    {
        // 描画を止めずにプロセス終了を確認し、成功時だけロード済み DLL に触れる
        const auto wait = WaitForSingleObject(m_gameBuildProcess, 0);
        if (wait == WAIT_TIMEOUT)
            return;
        DWORD exitCode = 0;
        const bool built = wait == WAIT_OBJECT_0 && GetExitCodeProcess(m_gameBuildProcess, &exitCode) && exitCode == 0;
        CloseHandle(std::exchange(m_gameBuildProcess, nullptr));
        m_editor.SetStatus(EditorState::Edit, false);

        if (!built)
        {
            const auto log = m_gameProjectRoot / L"Build/EditorGameBuild.log";
            Logger::Error("Game build failed. Log: " + PathToUtf8(log));
            m_editor.SetActionMessage("Game build failed. See Build/EditorGameBuild.log.");
            if (m_gameRuntime)
                m_editScenePath.clear();
            return;
        }

        CompleteGameBuild(m_gameBuildTarget);
    }

    void Engine::CompleteGameBuild(EditorState target)
    {
        const auto raw = m_editorExecutableDirectory / L"Game_raw.dll";
        const auto active = m_editorExecutableDirectory / L"Game.dll";
        const auto changed = HasDllChanges(raw, active);
        if (!changed)
        {
            Logger::Error("Could not compare Game_raw.dll with Game.dll");
            m_editor.SetActionMessage("Game DLL comparison failed. See Engine log.");
            if (m_gameRuntime)
                m_editScenePath.clear();
            return;
        }

        // 差分なしでも実体と DLL の static を作り直す。書き換えはアンロード後だけ行う
        UnloadGame();
        if (*changed)
        {
            if (!CopyFileW(raw.c_str(), active.c_str(), FALSE))
            {
                const auto code = GetLastError();
                Logger::Error("Could not copy Game_raw.dll to Game.dll (Win32 " + std::to_string(code) + ")");
                m_editor.SetActionMessage("Game DLL copy failed. See Engine log.");
                return;
            }

            // 新しい DLL が参照するデバッグシンボルをロード前に配置する
            const auto rawSymbols = m_editorExecutableDirectory / L"Game_raw.pdb";
            const auto activeSymbols = m_editorExecutableDirectory / L"Game.pdb";
            if (!CopyFileW(rawSymbols.c_str(), activeSymbols.c_str(), FALSE))
            {
                const auto code = GetLastError();
                if (code != ERROR_FILE_NOT_FOUND)
                    Logger::Warning("Could not update Game.pdb (Win32 " + std::to_string(code) + ")");
            }
        }
        if (!LoadGame(m_editorExecutableDirectory) || !RestoreEditorScene(target))
        {
            UnloadGame();
            m_editor.SetActionMessage("Game reload failed. See Engine log.");
            return;
        }

        m_editor.SetStatus(target, false);
        if (target == EditorState::Edit)
            m_editScenePath.clear();
        m_editor.SetActionMessage(target == EditorState::Edit ? "Compile complete" : "");
    }

    bool Engine::RestoreEditorScene(EditorState state)
    {
        // OnStart が読む時刻は新しい Play セッションの初期値にする
        if (state == EditorState::Play)
            m_time.Reset();
        const bool restored = SceneSystem::LoadScene(m_editScenePath) &&
            SceneSystem::CheckScene(m_assets.GetDatabase(), *m_gameRuntimeAPI, m_gameRuntime,
                nullptr, state == EditorState::Play);
        if (restored)
            m_editor.ResetWorld();
        return restored;
    }
#endif

    bool Engine::LoadGame([[maybe_unused]] const std::filesystem::path& executableDirectory)
    {
#if defined(HESTIA_TEST) && HESTIA_TEST
        const GameRuntimeAPI* runtimeAPI = GetGameRuntimeAPI();
#else
        // 作業ディレクトリから独立して、App と同じ場所の DLL を開く
        const auto gamePath = executableDirectory / L"Game.dll";
        m_gameModule = LoadLibraryW(gamePath.c_str());
        if (m_gameModule == nullptr)
        {
            const DWORD error = GetLastError();
            Logger::Error("Game.dll: load failed (Win32 " + std::to_string(error) + ")");
            return false;
        }

        // 入口とテーブルを確認してから、Runtime へ Engine 側の参照を渡す
        const auto getRuntimeAPI = reinterpret_cast<decltype(&GetGameRuntimeAPI)>(
            GetProcAddress(m_gameModule, "GetGameRuntimeAPI"));
        if (getRuntimeAPI == nullptr)
        {
            Logger::Error("Game.dll: GetGameRuntimeAPI export is missing");
            return false;
        }
        const GameRuntimeAPI* runtimeAPI = getRuntimeAPI();
#endif
        if (runtimeAPI == nullptr ||
            runtimeAPI->Create == nullptr ||
            runtimeAPI->Destroy == nullptr ||
            runtimeAPI->FixedUpdate == nullptr ||
            runtimeAPI->Update == nullptr ||
            runtimeAPI->LateUpdate == nullptr ||
            runtimeAPI->EndFrame == nullptr || runtimeAPI->QueryAttachedScripts == nullptr ||
            runtimeAPI->ReadScriptField == nullptr || runtimeAPI->WriteScriptField == nullptr ||
            runtimeAPI->AttachSceneScript == nullptr || runtimeAPI->FlushScripts == nullptr ||
            runtimeAPI->ClearSceneScripts == nullptr)
        {
            Logger::Error("Game.dll: invalid GameRuntimeAPI table");
            return false;
        }

        // GameRuntime の生成中から使えるように Engine 所有の API を接続する
        m_entityAPI = ECSSystem::CreateEntityAPI();
        m_gameEngineAPI = { &m_timeAPI, &m_entityAPI, &m_ecs.GetProcessAPI(), &m_logAPI, &m_assetAPI,
            &SceneAPI::Get(), &InputSystem::GetAPI() };
        m_gameRuntime = runtimeAPI->Create(&m_gameEngineAPI);
        if (m_gameRuntime == nullptr)
        {
            Logger::Error("Game.dll: GameRuntime creation failed");
            return false;
        }

        // Active 設定の通知先を含む Runtime の初期化が済んでから、更新用 API を保持する
        m_gameRuntimeAPI = runtimeAPI;
        ECSSystem::BindScriptAttachmentQuery(m_gameRuntime, runtimeAPI->QueryAttachedScripts);
#if HESTIA_EDITOR
        m_editor.BindScriptRuntime(runtimeAPI, m_gameRuntime);
#endif
        Logger::Log("GameRuntime initialized");
        return true;
    }

    void Engine::UnloadGame()
    {
        // GameRuntimeの借用は終了処理より前に解除する
#if HESTIA_EDITOR
        m_editor.BindScriptRuntime(nullptr, nullptr);
#endif
        ECSSystem::BindScriptAttachmentQuery(nullptr, nullptr);
        if (m_gameRuntime != nullptr)
        {
            m_gameRuntimeAPI->Destroy(m_gameRuntime);
            m_gameRuntime = nullptr;
            Logger::Log("GameRuntime finalized");
        }

        // DLL 内の関数テーブルへの参照をアンロード前に解除する
        m_gameRuntimeAPI = nullptr;
        m_gameEngineAPI = {};
        m_entityAPI = {};
        if (m_gameModule != nullptr)
        {
            FreeLibrary(m_gameModule);
            m_gameModule = nullptr;
        }
    }



    void Engine::Finalize()
    {
#if HESTIA_EDITOR
        // ビルドの出力先は raw DLL。Editor 終了時は完了待ちをせず、プロセスの借用だけを終える
        if (m_gameBuildProcess)
            CloseHandle(std::exchange(m_gameBuildProcess, nullptr));
#endif
        // Facade の参照先を解放する前に Game を終了する
        UnloadGame();
        SceneSystem::Finalize();
        InputSystem::Finalize();

        if (m_ecsInitialized)
        {
            m_ecs.Finalize();
            m_ecsInitialized = false;
        }

        if (m_assetAPIInitialized)
        {
            m_assetAPI.Finalize();
            m_assetAPIInitialized = false;
        }

        // Graphicsが保持する描画提出の借用参照をAssetの解放前に解除
        if (m_graphicsInitialized)
        {
            m_graphics.Finalize();
            m_graphicsInitialized = false;
        }

        if (m_assetsInitialized)
        {
            m_assets.Finalize();
            m_assetsInitialized = false;
        }

        if (m_timeAPIInitialized)
        {
            m_timeAPI.Finalize();
            m_timeAPIInitialized = false;
        }

        if (m_timeInitialized)
        {
            m_time.Finalize();
            m_timeInitialized = false;
        }

        m_applicationAPI = ApplicationAPI{};

        if (m_logInitialized)
        {
            // 他の System の終了処理が記録できるよう、ログは最後に終了する
            m_logAPI.Finalize();
            m_log.Finalize();
            m_logInitialized = false;
        }
    }

    WindowMessageResult Engine::ProcessMessage(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
    {
#if HESTIA_EDITOR
        // メイン HWND の UI が処理した結果は、既存の Engine API を通して App に返す
        const auto editorResult = m_editor.ProcessMessage(hwnd, message, wParam, lParam);
        // フォーカスの変更はキャプチャ中も入力状態とカーソル制限を更新する
        if (editorResult != 0 && message != WM_KILLFOCUS && message != WM_SETFOCUS)
            return { true, editorResult };
#endif

        InputSystem::KeyboardHook(message, wParam, lParam);
        WindowMessageResult result;
        result.m_handled = InputSystem::MouseHook(hwnd, message, wParam, lParam, result.m_value);
        return result;
    }

    void Engine::FixedUpdate(float deltaTime)
    {
#if HESTIA_EDITOR
        if (!m_editorStep.ShouldUpdate(m_editor.GetEditorState()))
            return;
#endif
        if (m_timeInitialized)
        {
            HESTIA_PROFILE_SCOPE(Profiler::Section::FixedUpdate);
            m_time.UpdateFixed(deltaTime);
            if (m_ecsInitialized)
                ECSSystem::Run(ECSProcessPhase::FixedUpdate);
            if (m_gameRuntime != nullptr)
                m_gameRuntimeAPI->FixedUpdate(m_gameRuntime);
        }
    }

    void Engine::FrameExecute(float deltaTime)
    {
        if (!m_graphicsInitialized || !m_timeInitialized)
            return;

#if HESTIA_EDITOR
        // App の開始間隔は、描画・待機を終えた前フレームに対応する
        Profiler::PublishPreviousFrame(deltaTime);
#endif

        // 通常更新から新しい寸法を参照できるよう、前フレームの表示サイズをここで反映する
#if HESTIA_EDITOR
        GraphicsSystem::ResizeScreen(m_editor.GetGameScreenSize());
        const bool updateGame = m_editorStep.ShouldUpdate(m_editor.GetEditorState());
#else
        const HWND window = m_applicationAPI.GetWindowHandle();
        RECT client{};
        if (!IsIconic(window) && GetClientRect(window, &client))
            GraphicsSystem::ResizeScreen({ static_cast<float>(client.right), static_cast<float>(client.bottom) });
        constexpr bool updateGame = true;
#endif
        if (updateGame)
            m_time.Update(deltaTime);

        if (m_ecsInitialized)
        {
            // ゲーム更新はモードで制御し、その中で既存の phase 順を保つ
            if (updateGame)
            {
                {
                    HESTIA_PROFILE_SCOPE(Profiler::Section::ECS);
                    ECSSystem::Run(ECSProcessPhase::FrameBegin);
                    ECSSystem::Run(ECSProcessPhase::Update);
                }
                if (m_gameRuntime != nullptr)
                {
                    HESTIA_PROFILE_SCOPE(Profiler::Section::Script);
                    m_gameRuntimeAPI->Update(m_gameRuntime);
                }
                {
                    HESTIA_PROFILE_SCOPE(Profiler::Section::ECS);
                    ECSSystem::Run(ECSProcessPhase::LateUpdate);
                }
                if (m_gameRuntime != nullptr)
                {
                    HESTIA_PROFILE_SCOPE(Profiler::Section::Script);
                    m_gameRuntimeAPI->LateUpdate(m_gameRuntime);
                }
            }

            // Edit と Pause でも最新の World を描画する
            HESTIA_PROFILE_SCOPE(Profiler::Section::ECS);
            ECSSystem::Run(ECSProcessPhase::PreRender);
        }
#if HESTIA_EDITOR
        // 固定更新でも使った Step は通常更新が終わってから消費する
        m_editorStep.FinishFrame();
#endif

        // PreRenderで収集した描画提出を記録
        m_graphics.Render();
        {
            HESTIA_PROFILE_SCOPE(Profiler::Section::FrameEnd);
#if HESTIA_EDITOR
            // Editor の走査終了後、Script 通知と Scene 保存までにコマンドを反映する
            m_editor.ApplyPendingCommands();
#endif
            // Script の終了処理が済んでから、破棄予約された Entity の実体を解放する
            if (m_gameRuntime != nullptr)
                m_gameRuntimeAPI->EndFrame(m_gameRuntime);
            if (m_ecsInitialized)
            {
                ECSSystem::EndFrame();

                // 反映済みWorldを保存してから、保留されたSceneを切り替える
#if HESTIA_EDITOR
                if (!ProcessEditorRequests())
                {
                    if (CanEditScene())
                        SceneSystem::SerializeScene();
                    const bool startScripts = m_editor.GetEditorState() != EditorState::Edit;
                    bool reloaded = false;
                    if (m_gameRuntime && !SceneSystem::CheckScene(m_assets.GetDatabase(), *m_gameRuntimeAPI,
                        m_gameRuntime, &reloaded, startScripts))
                        m_applicationAPI.RequestQuit();
                    else if (reloaded)
                        m_editor.ResetWorld();
                }
#else
                SceneSystem::SerializeScene();
                if (m_gameRuntime && !SceneSystem::CheckScene(m_assets.GetDatabase(), *m_gameRuntimeAPI, m_gameRuntime))
                    m_applicationAPI.RequestQuit();
#endif
            }

            // Scene 復元時の OnStart まで現フレームの遷移を参照できるようにする
            InputSystem::EndFrame();
        }
#if HESTIA_EDITOR
        Profiler::CompleteFrame();
#endif
    }
}
