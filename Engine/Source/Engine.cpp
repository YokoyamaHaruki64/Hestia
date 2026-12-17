/*=============================================================================

 File   : Engine.cpp
 Desc   : Engine の初期化、終了、通知・更新処理を実装する。

------------------------------------------------------------------------------

 Date   : 2026/10/06
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Engine.h"
#include "Profiler/Profiler.h"

#include <filesystem>
#include <fstream>

#include "API/SceneAPI.h"
#include "Graphics/Camera.h"
#include "Graphics/DX12Support.h"
#include "Graphics/StaticRenderSync.h"
#include "Input/InputSystem.h"
#include "Scene/SceneSystem.h"
#include "Utility/Include/StringUtils.h"
#include "Utility/Include/WinFileSystem.h"

#if HESTIA_EDITOR
#include <shlobj.h>

#include <algorithm>
#include <array>
#include <memory>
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
        Profiler::Initialize();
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
        WinFileSystem::Init(window, [](std::string_view message) { Logger::Error(std::string(message)); });
        if (!InputSystem::Initialize(window))
        {
            Logger::Error("Could not register mouse Raw Input");
            Finalize();
            return false;
        }

        m_time.Initialize();
        m_timeInitialized = true;

        // Window の表示後に、メニューと外枠を除いた最初のクライアント寸法を使う
        RECT client{};
        if (!GetClientRect(window, &client))
        {
            Logger::Error("Could not query the client area");
            Finalize();
            return false;
        }
        Vector2 initialGameSize{};
#if HESTIA_EDITOR
        initialGameSize = m_editor.GetGameScreenSize();
#endif
        if (!m_graphics.Initialize(window, client.right, client.bottom, initialGameSize))
        {
            Finalize();
            return false;
        }
        m_graphicsInitialized = true;

#if HESTIA_EDITOR
        if (!m_editor.Initialize(window, m_graphics.GetInitDevice(), m_graphics.GetInitCommandQueue(),
            DXGI_FORMAT_R8G8B8A8_UNORM, DX12_FRAME_COUNT, &m_graphics))
        {
            Finalize();
            return false;
        }
        m_graphics.SetPresentTarget(nullptr);
        m_graphics.SetAutoSubmitGameCamera(false);

        if (!m_editor.LoadAssetBrowserIcons(m_sdkRoot / "EditorIcon" / "AssetBrowserIcons.png"))
        {
            Finalize();
            return false;
        }
        m_editor.SetLayoutPath(m_gameProjectRoot / "ProjectSettings" / "EditorLayout.ini");
        m_editorExecutableDirectory = executableDirectory;

        // 配布版では Game プロジェクトを同梱せず、配置済みの DLL で再生する
        std::error_code projectError;
        m_canBuildGame = std::filesystem::is_regular_file(m_gameProjectRoot / L"Game/Game.vcxproj", projectError);
        m_editor.SetCanBuildGame(m_canBuildGame);
#endif

        if (!m_assets.Initialize(&m_graphics, m_gameProjectRoot / "Assets", m_sdkRoot / "BuiltinAssets"))
        {
            Finalize();
            return false;
        }
        m_assetsInitialized = true;

        if (const auto* missing = AssetSystem::Get(AssetSystem::Load<Material>("Materials/MissingMaterial.material")))
            m_graphics.SetMissingMaterial(missing);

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

        // Scene 復元開始前に配線し、World 全消去と個別更新の順序を維持する
        StaticRenderSync::MarkWorldReset();
        ECSSystem::SetStaticEntityChangedCallback(nullptr, [](void*, EntityHandle entity)
        {
            if (entity.IsValid())
                StaticRenderSync::MarkDirty(entity);
            else
                StaticRenderSync::MarkWorldReset();
        });

#if HESTIA_EDITOR
        // ECS に登録された Handle を使い、初回描画前に Inspector の定義を構築する
        m_editor.InitializeProcessInspectors(ECSSystem::GetEditorProcesses());
#endif

        // Game の初期化と Facade の接続は、参照先の System が揃ってから行う
        if (!LoadGame(executableDirectory))
        {
            Finalize();
            return false;
        }

        // Camera を含まない Scene でも描画できるよう初回の行列を用意する
        const Vector3 defaultCameraPosition{ 440.0f, 275.0f, -820.0f };
        GraphicsSystem::SetGameCamera(CameraConstants::FromPose(
            defaultCameraPosition, Quaternion::LookRotation(-defaultCameraPosition), CameraProjection{}));

        // 起動 Scene の Entity と Script を最初の更新までに復元する
        if (!SceneSystem::LoadScene("Scenes/Startup.scene") ||
            !SceneSystem::CheckScene(m_assets.GetDatabase(), *m_gameRuntimeAPI, m_gameRuntime,
                nullptr, !HESTIA_EDITOR))
        {
            Finalize();
            return false;
        }

#if HESTIA_EDITOR
        m_editor.RegisterFileMenu(m_applicationAPI, m_assets.GetDatabase(), m_editSceneGuid);
        // 初期化中は Application から WM_SIZE が届かないため、メニュー追加後のクライアント寸法を BackBuffer へ反映する
        if (GetClientRect(window, &client))
        {
            const int width = IsIconic(window) ? 0 : client.right;
            const int height = IsIconic(window) ? 0 : client.bottom;
            m_graphics.OnWindowResized(width, height);
        }
#endif
        // 初期化と既定 Scene の登録完了後に常駐レンダースレッドを起動する
        m_graphics.StartRenderThread();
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
                return *target == EditorState::Play && PrepareEditorSession(EditorState::Play);
            if (*target == EditorState::Edit)
            {
                // Stop は同フレームにゲームが予約した切り替えより先に扱う
                if (RestoreEditorScene(EditorState::Edit))
                {
                    m_editSceneGuid = {};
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
        if (action == EditorAction::Compile && state == EditorState::Edit && m_canBuildGame)
            return PrepareEditorSession(EditorState::Edit);
        if (action == EditorAction::Step && state == EditorState::Pause)
            m_editorStep.Request();
        return false;
    }

    bool Engine::PrepareEditorSession(EditorState target)
    {
        // DLL の再接続に失敗したあとは、Script の実体がない World で元の保存を上書きしない
        AssetGuid savedGuid = m_editSceneGuid;
        if (m_gameRuntime)
        {
            // Play は File メニューと同じ保存を使い、Compile は Scene だけを書き出す
            if (target == EditorState::Play)
            {
                m_editor.Save();
                if (!m_editor.ProcessSaveRequest())
                    return false;
            }
            else if (!m_editor.SaveScene())
                return false;
            savedGuid = SceneSystem::GetLastSavedSceneGuid();
        }

        // 配布版は保存後に同梱 DLL を読み直し、ビルド成果物の確認を省く
        if (!m_canBuildGame)
        {
            m_editSceneGuid = savedGuid;
            ReloadEditorGame(target, false);
            return true;
        }

        // 最新の DLL が揃っていれば、Play は MSBuild を起動せずシーンを復元する
        if (target == EditorState::Play && IsGameBuildCurrent(m_sdkRoot, m_editorExecutableDirectory / L"Game_raw.dll"))
        {
            m_editSceneGuid = savedGuid;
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
            L" /flp:LogFile=EditorGameBuild.log;Verbosity=normal;Encoding=UTF-8"
            L" /bl:EditorGameBuild.binlog";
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
        m_editSceneGuid = savedGuid;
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
                m_editSceneGuid = {};
            return;
        }

        CompleteGameBuild(m_gameBuildTarget);
    }

    void Engine::CompleteGameBuild(EditorState target)
    {
        // 比較に失敗した場合は、使用中の DLL をアンロードせずに Edit に留まる
        const auto raw = m_editorExecutableDirectory / L"Game_raw.dll";
        const auto active = m_editorExecutableDirectory / L"Game.dll";
        const auto changed = HasDllChanges(raw, active);
        if (!changed)
        {
            Logger::Error("Could not compare Game_raw.dll with Game.dll");
            m_editor.SetActionMessage("Game DLL comparison failed. See Engine log.");
            if (m_gameRuntime)
                m_editSceneGuid = {};
            return;
        }

        ReloadEditorGame(target, *changed);
    }

    void Engine::ReloadEditorGame(EditorState target, bool replaceDll)
    {
        // 差分なしでも実体と DLL の static を作り直す。書き換えはアンロード後だけ行う
        UnloadGame();
        if (replaceDll)
        {
            const auto raw = m_editorExecutableDirectory / L"Game_raw.dll";
            const auto active = m_editorExecutableDirectory / L"Game.dll";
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

        // 保存した Scene を再ロードできた時点でモードを確定する
        if (!LoadGame(m_editorExecutableDirectory) || !RestoreEditorScene(target))
        {
            Logger::Error("Could not reload Game.dll and restore the saved editor scene");
            UnloadGame();
            m_editor.SetActionMessage("Game reload failed. See Engine log.");
            return;
        }

        if (target == EditorState::Play)
            Profiler::Reset();
        m_editor.SetStatus(target, false);
        if (target == EditorState::Edit)
            m_editSceneGuid = {};
        m_editor.SetActionMessage(target == EditorState::Edit ? "Compile complete" : "");
    }

    bool Engine::RestoreEditorScene(EditorState state)
    {
        // OnStart が読む時刻は新しい Play セッションの初期値にする
        if (state == EditorState::Play)
            m_time.Reset();
        const auto* scene = m_assets.GetDatabase().FindByGuid(m_editSceneGuid);
        const bool restored = scene && SceneSystem::LoadScene(scene->m_path) &&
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
        if (runtimeAPI != nullptr && runtimeAPI->m_abiVersion != GameRuntimeAPI::ABI_VERSION)
        {
            Logger::Error("Game.dll: GameRuntimeAPI ABI mismatch. Rebuild the Game project.");
            return false;
        }
        if (runtimeAPI == nullptr ||
            runtimeAPI->Create == nullptr ||
            runtimeAPI->Destroy == nullptr ||
            runtimeAPI->FixedUpdate == nullptr ||
            runtimeAPI->Update == nullptr ||
            runtimeAPI->LateUpdate == nullptr ||
            runtimeAPI->EndFrame == nullptr || runtimeAPI->QueryAttachedScripts == nullptr ||
            runtimeAPI->ReadScriptField == nullptr || runtimeAPI->WriteScriptField == nullptr ||
            runtimeAPI->AttachSceneScript == nullptr || runtimeAPI->FlushScripts == nullptr ||
            runtimeAPI->ClearSceneScripts == nullptr || runtimeAPI->QueryRegisteredScripts == nullptr ||
            runtimeAPI->DetachSceneScript == nullptr)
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
        // Facade や Asset を解放する前に、描画中のキューとオーバーレイを静止させる
        if (m_graphicsInitialized)
        {
            m_graphics.Flush(true);
            m_graphics.ClearOverlayHooks();
        }

        // Facade の参照先を解放する前に Game を終了する
        UnloadGame();
        SceneSystem::Finalize();
        InputSystem::Finalize();

        if (m_ecsInitialized)
        {
#if HESTIA_EDITOR
            m_editor.ClearProcessInspectors();
#endif
            ECSSystem::SetStaticEntityChangedCallback(nullptr, nullptr);
            StaticRenderSync::MarkWorldReset();
            m_ecs.Finalize();
            m_ecsInitialized = false;
        }

        if (m_assetAPIInitialized)
        {
            m_assetAPI.Finalize();
            m_assetAPIInitialized = false;
        }

        if (m_graphicsInitialized)
        {
            m_graphics.StopRenderThread();
            m_graphics.ClearOverlayHooks();
        }
#if HESTIA_EDITOR
        m_editor.Finalize();
#endif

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
            Profiler::Shutdown();
            m_logAPI.Finalize();
            m_log.Finalize();
            m_logInitialized = false;
        }
    }

    WindowMessageResult Engine::ProcessMessage(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
    {
        if (message == WM_SIZE && hwnd == m_applicationAPI.GetWindowHandle() && m_graphicsInitialized)
        {
            const int width = wParam == SIZE_MINIMIZED ? 0 : static_cast<int>(LOWORD(lParam));
            const int height = wParam == SIZE_MINIMIZED ? 0 : static_cast<int>(HIWORD(lParam));
            m_graphics.OnWindowResized(width, height);
#if !HESTIA_EDITOR
            if (width > 0 && height > 0)
                GraphicsSystem::ResizeScreen({ static_cast<float>(width), static_cast<float>(height) });
#endif
        }

#if HESTIA_EDITOR
        // メイン HWND の UI が処理した結果は、既存の Engine API を通して App に返す
        const auto editorResult = m_editor.ProcessMessage(hwnd, message, wParam, lParam);
        // フォーカスの変更はキャプチャ中も入力状態とカーソル制限を更新する
        if (editorResult.m_handled && message != WM_KILLFOCUS && message != WM_SETFOCUS)
            return editorResult;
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
#if HESTIA_EDITOR
            // 固定更新の初回から通常フレーム末尾まで同じIDを使う
            if (m_profileFrameId == 0)
            {
                m_profileFrameId = ++m_nextProfileFrameId;
                Profiler::BeginMainFrame(m_profileFrameId);
            }
#endif
            HE_PROFILE_BREAKDOWN(MainBreakdownCategory::FixedUpdate);
            m_time.UpdateFixed(deltaTime);
            if (m_ecsInitialized)
                ECSSystem::Run(ECSProcessPhase::FixedUpdate);
            if (m_gameRuntime != nullptr)
            {
                HE_PROFILE_SCOPE("Script Fixed Update");
                m_gameRuntimeAPI->FixedUpdate(m_gameRuntime);
            }
        }
    }

    void Engine::FrameExecute(float deltaTime)
    {
        if (!m_graphicsInitialized || !m_timeInitialized)
            return;

#if HESTIA_EDITOR
        const bool updateGame = m_editorStep.ShouldUpdate(m_editor.GetEditorState());
        // Appの開始間隔は、描画・待機を終えた前フレームに対応する
        Profiler::SetFrameInterval(m_previousProfileFrameId, deltaTime, m_previousProfileMode);

        auto profileMode = ProfileRecordMode::Off;
        if (updateGame)
            profileMode = ProfileRecordMode::FullHistory;
        else if (m_editor.NeedsLiveStats())
            profileMode = ProfileRecordMode::LiveStatsOnly;

        // 固定更新で予約済みのIDを使い、Live専用IDでは履歴の連番を進めない
        if (m_profileFrameId == 0)
        {
            if (profileMode == ProfileRecordMode::FullHistory)
                m_profileFrameId = ++m_nextProfileFrameId;
            else if (profileMode == ProfileRecordMode::LiveStatsOnly)
                m_profileFrameId = ++m_nextLiveProfileFrameId;

            if (profileMode != ProfileRecordMode::Off || m_previousProfileMode != ProfileRecordMode::Off)
                Profiler::BeginMainFrame(m_profileFrameId, profileMode);
        }

        // 通常更新から新しい寸法を参照できるよう、前フレームの表示サイズを反映する
        GraphicsSystem::ResizeScreen(m_editor.GetGameScreenSize());
#else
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
                    HE_PROFILE_BREAKDOWN(MainBreakdownCategory::ECS);
                    {
                        HE_PROFILE_SCOPE("ECS FrameBegin");
                        ECSSystem::Run(ECSProcessPhase::FrameBegin);
                    }
                    {
                        HE_PROFILE_SCOPE("ECS Update");
                        ECSSystem::Run(ECSProcessPhase::Update);
                    }
                }
                if (m_gameRuntime != nullptr)
                {
                    HE_PROFILE_BREAKDOWN(MainBreakdownCategory::Script);
                    HE_PROFILE_SCOPE("Script Update");
                    m_gameRuntimeAPI->Update(m_gameRuntime);
                }
                {
                    HE_PROFILE_BREAKDOWN(MainBreakdownCategory::ECS);
                    HE_PROFILE_SCOPE("ECS LateUpdate");
                    ECSSystem::Run(ECSProcessPhase::LateUpdate);
                }
                if (m_gameRuntime != nullptr)
                {
                    HE_PROFILE_BREAKDOWN(MainBreakdownCategory::Script);
                    HE_PROFILE_SCOPE("Script LateUpdate");
                    m_gameRuntimeAPI->LateUpdate(m_gameRuntime);
                }
            }

            // Edit と Pause でも最新の World を描画する
            HE_PROFILE_BREAKDOWN(MainBreakdownCategory::ECS);
            HE_PROFILE_SCOPE("ECS PreRender");
            ECSSystem::Run(ECSProcessPhase::PreRender);

            // Transform と構造変更の反映が終わった時点で差分を確定する
            StaticRenderSync::PreRender();
        }
#if HESTIA_EDITOR
        // 固定更新でも使った Step は通常更新が終わってから消費する
        m_editorStep.FinishFrame();
        m_graphics.SetCurrentFrameProfile(m_profileFrameId, profileMode);
        {
            const HWND window = m_applicationAPI.GetWindowHandle();
            RECT client{};
            const bool mainVisible = window && !IsIconic(window) && GetClientRect(window, &client) &&
                client.right > 0 && client.bottom > 0;
            const auto profileStepFrameId =
                m_editor.GetEditorState() == EditorState::Pause && profileMode == ProfileRecordMode::FullHistory
                ? m_profileFrameId : 0;
            m_editor.PrepareFrame(m_graphics, mainVisible, profileStepFrameId);
        }
#endif

        // PreRenderで収集した描画提出を記録
        m_graphics.Render();
        {
            HE_PROFILE_BREAKDOWN(MainBreakdownCategory::FrameEnd);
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
                // Pause中の書き出しはStopでWorldが入れ替わる前に済ませる
                if (m_editor.GetEditorState() == EditorState::Pause)
                    SceneSystem::SerializeScene();

                const bool proceed = m_editor.ProcessFileActions(m_applicationAPI);
                if (!proceed)
                    m_editor.TakeAction();
                if (proceed && !ProcessEditorRequests())
                {
                    if (m_editor.GetEditorState() == EditorState::Edit && m_gameRuntime)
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
        Profiler::EndMainFrame();
        m_previousProfileFrameId = std::exchange(m_profileFrameId, 0);
        m_previousProfileMode = profileMode;
#endif
    }
}
