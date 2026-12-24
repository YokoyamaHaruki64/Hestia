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

#include <charconv>
#include <exception>
#include <filesystem>
#include <fstream>
#include <shellapi.h>
#include <string_view>

#include "API/SceneAPI.h"
#include "Asset/LightingLibrary.h"
#include "Graphics/Camera.h"
#include "Graphics/DX12Support.h"
#include "ECSProcess/Rendering/StaticRenderSync.h"
#include "Input/InputSystem.h"
#include "Scene/SceneSystem.h"
#include "Serialize/EntitySnapshot.h"
#include "Utility/Include/StringUtils.h"
#include "Utility/Include/WinFileSystem.h"

#include <utility>

namespace Hestia
{
    namespace
    {
        // 未処理の例外による終了を、Fatalと同じ記録とダイアログで伝える
        [[noreturn]] void ReportTerminate()
        {
            std::string message = "Unhandled exception";
            if (const auto exception = std::current_exception())
            {
                // 種類と内容を得るため、例外を投げ直して受け取る
                try
                {
                    std::rethrow_exception(exception);
                }
                catch (const std::exception& error)
                {
                    message += ": ";
                    message += error.what();
                }
                catch (...)
                {
                    // std::exception以外は内容を取り出せないため、既定の本文のまま伝える
                }
            }
            Logger::Fatal(message);
        }

        // 実行ファイルのフォルダを返す。設定と Game.dll の配置の基準にする
        std::filesystem::path GetExecutableDirectory()
        {
            // 長い実行ファイルパスでも設定と Game.dll の配置を基準にできるようにする
            std::wstring executablePath(MAX_PATH, L'\0');
            for (;;)
            {
                const DWORD length = GetModuleFileNameW(nullptr, executablePath.data(),
                    static_cast<DWORD>(executablePath.size()));
                if (length == 0)
                    Logger::Fatal("Could not resolve the executable directory (Win32 " + std::to_string(GetLastError()) + ")");
                if (length < executablePath.size())
                {
                    executablePath.resize(length);
                    return std::filesystem::path(executablePath).parent_path();
                }
                executablePath.resize(executablePath.size() * 2);
            }
        }

        // 計測の条件を変えるための起動引数
        struct LaunchOptions
        {
            JobSystemConfig jobs;       // -workers N：ワーカー数。省けば自動決定
            bool debugLayer = true;     // -nodebuglayer：D3D12 の Debug Layer を切る。記録の CPU 時間を測るため
        };

        LaunchOptions ReadLaunchOptions()
        {
            LaunchOptions options;
            int count = 0;
            const auto arguments = CommandLineToArgvW(GetCommandLineW(), &count);
            if (!arguments)
                return options;

            for (int index = 1; index < count; ++index)
            {
                const std::wstring_view argument = arguments[index];
                if (argument == L"-nodebuglayer")
                {
                    options.debugLayer = false;
                    continue;
                }
                if (argument != L"-workers" || index + 1 >= count)
                    continue;

                // 解析できない値は自動決定のまま続ける
                const auto text = PathToUtf8(arguments[++index]);
                std::uint32_t workers = 0;
                const auto result = std::from_chars(text.data(), text.data() + text.size(), workers);
                if (result.ec == std::errc{} && result.ptr == text.data() + text.size() && workers > 0)
                    options.jobs.workerCount = workers;
                else
                    Logger::Warning("Ignored the invalid -workers value '" + text + "'");
            }
            LocalFree(arguments);
            return options;
        }
    }

    Engine::~Engine()
    {
        Finalize();
    }

    void Engine::Initialize(const ApplicationAPI& applicationAPI)
    {
        // 以降の失敗と未処理の例外を記録できるよう、ログを最初に用意する
        // 初期化の失敗は失敗した場所でFatalを呼び、戻らない
        std::set_terminate(&ReportTerminate);
        m_log.Initialize();
        Profiler::Initialize();

        // ワーカーの計測の記録先がProfilerの寿命に収まるよう、Profilerの直後、JobSystemを使う各Systemより前に起動する
        const auto options = ReadLaunchOptions();
        m_jobs.Initialize(options.jobs);
        m_applicationAPI = applicationAPI;

        // AssetDB と DXC が共有するルートを、System 初期化前に確定する
        const auto executableDirectory = GetExecutableDirectory();
        ReadRootPaths(executableDirectory);

        // GameRuntime が入力 API を使う前に、App の Window へマウス入力を登録する
        const HWND window = m_applicationAPI.GetWindowHandle();
        WinFileSystem::Init(window, [](std::string_view message) { Logger::Error(std::string(message)); });
        InputSystem::Initialize(window);

        m_time.Initialize();

        // Window の表示後に、メニューと外枠を除いた最初のクライアント寸法を使う
        RECT client{};
        if (!GetClientRect(window, &client))
            Logger::Fatal("Could not query the client area (Win32 " + std::to_string(GetLastError()) + ")");
        Vector2 initialGameSize{};
#if HESTIA_EDITOR
        initialGameSize = m_editor.GetGameScreenSize();
#endif
        m_graphics.Initialize(window, client.right, client.bottom, initialGameSize, options.debugLayer);

#if HESTIA_EDITOR
        m_editor.Initialize(window, m_graphics.GetInitDevice(), m_graphics.GetInitCommandQueue(),
            DXGI_FORMAT_R8G8B8A8_UNORM, DX12_FRAME_COUNT, &m_graphics);
        m_graphics.SetPresentTarget(nullptr);
        m_graphics.SetAutoSubmitGameCamera(false);

        m_editor.LoadAssetBrowserIcons(m_sdkRoot / "EditorIcon" / "AssetBrowserIcons.png");
        m_editor.SetLayoutPath(m_gameProjectRoot / "ProjectSettings" / "EditorLayout.ini");
        m_editorExecutableDirectory = executableDirectory;

        // Editor が要求できる Engine の操作を結び付け、Edit／Play の手順とビルドを Editor 側へ渡す
        const EditorEngineOperations operations{
            this,
            [](void* engine, bool replaceDll) { return static_cast<Engine*>(engine)->ReloadGameForEditor(replaceDll); },
            [](void* engine, const AssetGuid& scene, bool play)
            {
                return static_cast<Engine*>(engine)->RestoreSceneForEditor(scene, play);
            },
            [](void* engine) { static_cast<Engine*>(engine)->UnloadGame(); }
        };
        m_editor.InitializeSession(operations, m_sdkRoot, m_gameProjectRoot, executableDirectory);
#endif

        // 外部初期化（Editor の ImGui）が Device と Queue の借用を終えてから、Asset・ECS・起動 Scene より前に起動する
        // 以後の転送・Resize・コマンドはすべて最初のフレームの先頭でまとめて消化する
        m_graphics.StartRenderThread();

        m_assets.Initialize(m_gameProjectRoot / "Assets", m_sdkRoot / "BuiltinAssets");

        // .matsh は .litsh の番号と本文を使うので、Material より先に全 .litsh を読む
        LightingLibrary::Initialize(m_gameProjectRoot / "ProjectSettings" / "Lighting.yaml");
        m_graphics.LoadToneMap();

        if (const auto* missing = AssetSystem::Get(AssetSystem::Load<Material>("Materials/MissingMaterial.material")))
            m_graphics.SetMissingMaterial(missing);

        m_ecs.Initialize();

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
        m_editor.InitializeProcessInspectors(ECSSystem::GetProcesses());
#endif

        // Game の初期化と Facade の接続は、参照先の System が揃ってから行う
        if (const auto error = LoadGame(executableDirectory); !error.empty())
            Logger::Fatal(error);

        // Camera を含まない Scene でも描画できるよう初回の行列を用意する
        const Vector3 defaultCameraPosition{ 440.0f, 275.0f, -820.0f };
        GraphicsSystem::SetGameCamera(CameraConstants::FromPose(
            defaultCameraPosition, Quaternion::LookRotation(-defaultCameraPosition), CameraProjection{}));

        // 起動 Scene の Entity と Script を最初の更新までに復元する。失敗の詳細はSceneSystemがログに残す
        if (!SceneSystem::LoadScene("Scenes/Startup.scene") ||
            !SceneSystem::CheckScene(m_assets.GetDatabase(), *m_gameRuntimeAPI, m_gameRuntime,
                nullptr, !HESTIA_EDITOR))
            Logger::Fatal("Could not load the startup scene 'Scenes/Startup.scene'. See the log for details.");

#if HESTIA_EDITOR
        m_editor.RegisterFileMenu(m_applicationAPI, m_assets.GetDatabase(), m_editor.GetSession().GetPlaySourceSceneGuid());
        // 初期化中は Application から WM_SIZE が届かないため、メニュー追加後のクライアント寸法を BackBuffer へ反映する
        if (GetClientRect(window, &client))
        {
            const int width = IsIconic(window) ? 0 : client.right;
            const int height = IsIconic(window) ? 0 : client.bottom;
            m_graphics.OnWindowResized(width, height);
        }
#endif
    }

    void Engine::ReadRootPaths(const std::filesystem::path& executableDirectory)
    {
        // ビルドや配布が記録したリポジトリルートを読み、相対パスは設定の位置から解決する
        const auto filePath = executableDirectory / L"HestiaPaths.txt";
        std::ifstream file(filePath);
        std::string gameLine;
        std::string sdkLine;
        std::string extraLine;
        if (!std::getline(file, gameLine) || !std::getline(file, sdkLine) ||
            std::getline(file, extraLine) || file.bad())
            Logger::Fatal("Expected two UTF-8 path lines in '" + PathToUtf8(filePath) + "'");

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
            Logger::Fatal("Invalid game or SDK root in '" + PathToUtf8(filePath) + "'");
    }

#if HESTIA_EDITOR
    std::string Engine::ReloadGameForEditor(bool replaceDll)
    {
        // 差分なしでも実体と DLL の static を作り直す。書き換えはアンロード後だけ行う
        UnloadGame();
        if (replaceDll)
        {
            const auto raw = m_editorExecutableDirectory / L"Game_raw.dll";
            const auto active = m_editorExecutableDirectory / L"Game.dll";
            if (!CopyFileW(raw.c_str(), active.c_str(), FALSE))
                return "Could not copy Game_raw.dll to Game.dll (Win32 " + std::to_string(GetLastError()) + ")";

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

        // 読み込みに失敗した途中の Runtime を残さない
        auto error = LoadGame(m_editorExecutableDirectory);
        if (!error.empty())
            UnloadGame();
        return error;
    }

    bool Engine::RestoreSceneForEditor(const AssetGuid& sceneGuid, bool play)
    {
        // OnStart が読む時刻は新しい Play セッションの初期値にする
        if (play)
            m_time.Reset();
        const auto* scene = m_assets.GetDatabase().FindByGuid(sceneGuid);
        return scene && m_gameRuntime && SceneSystem::LoadScene(scene->path) &&
            SceneSystem::CheckScene(m_assets.GetDatabase(), *m_gameRuntimeAPI, m_gameRuntime, nullptr, play);
    }
#endif

    std::string Engine::LoadGame([[maybe_unused]] const std::filesystem::path& executableDirectory)
    {
#if defined(HESTIA_TEST) && HESTIA_TEST
        const GameRuntimeAPI* runtimeAPI = GetGameRuntimeAPI();
#else
        // 作業ディレクトリから独立して、App と同じ場所の DLL を開く
        const auto gamePath = executableDirectory / L"Game.dll";
        m_gameModule = LoadLibraryW(gamePath.c_str());
        if (m_gameModule == nullptr)
            return "Game.dll: load failed (Win32 " + std::to_string(GetLastError()) + ")";

        // 入口とテーブルを確認してから、Runtime へ Engine 側の参照を渡す
        const auto getRuntimeAPI = reinterpret_cast<decltype(&GetGameRuntimeAPI)>(
            GetProcAddress(m_gameModule, "GetGameRuntimeAPI"));
        if (getRuntimeAPI == nullptr)
            return "Game.dll: GetGameRuntimeAPI export is missing";
        const GameRuntimeAPI* runtimeAPI = getRuntimeAPI();
#endif
        if (runtimeAPI != nullptr && runtimeAPI->abiVersion != GameRuntimeAPI::ABI_VERSION)
            return "Game.dll: GameRuntimeAPI ABI mismatch. Rebuild the Game project.";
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
            return "Game.dll: invalid GameRuntimeAPI table";

        // GameRuntime の生成中から使えるように、各 System の static 窓口に結び付けたテーブルを組み立てる
        m_timeAPI = CreateTimeAPI(m_time);
        m_logAPI = CreateLogAPI();
        m_assetAPI = CreateAssetAPI();
        m_entityAPI = ECSSystem::CreateEntityAPI();
        m_sceneAPI = CreateSceneAPI();
        m_inputAPI = CreateInputAPI();
        m_gameEngineAPI = { &m_timeAPI, &m_entityAPI, &m_ecs.GetProcessAPI(), &m_logAPI, &m_assetAPI,
            &m_sceneAPI, &m_inputAPI };
        m_gameRuntime = runtimeAPI->Create(&m_gameEngineAPI);
        if (m_gameRuntime == nullptr)
            return "Game.dll: GameRuntime creation failed";

        // Active 設定の通知先を含む Runtime の初期化が済んでから、更新用 API を保持する
        m_gameRuntimeAPI = runtimeAPI;
        EntitySnapshot::BindScriptAttachmentQuery(m_gameRuntime, runtimeAPI->QueryAttachedScripts);
#if HESTIA_EDITOR
        m_editor.BindScriptRuntime(runtimeAPI, m_gameRuntime);
#endif
        return {};
    }

    void Engine::UnloadGame()
    {
        // GameRuntimeの借用は終了処理より前に解除する
#if HESTIA_EDITOR
        m_editor.BindScriptRuntime(nullptr, nullptr);
#endif
        EntitySnapshot::BindScriptAttachmentQuery(nullptr, nullptr);
        if (m_gameRuntime != nullptr)
        {
            m_gameRuntimeAPI->Destroy(m_gameRuntime);
            m_gameRuntime = nullptr;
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

        // Facade や Asset を解放する前に、描画中のキューとオーバーレイを静止させる
        m_graphics.Flush(true);
        m_graphics.ClearOverlayHooks();

        // Facade の参照先を解放する前に Game を終了する
        UnloadGame();
        SceneSystem::Finalize();
        InputSystem::Finalize();

#if HESTIA_EDITOR
        m_editor.ClearProcessInspectors();
#endif
        ECSSystem::SetStaticEntityChangedCallback(nullptr, nullptr);
        StaticRenderSync::MarkWorldReset();
        m_ecs.Finalize();

        m_graphics.StopRenderThread();
        m_graphics.ClearOverlayHooks();
#if HESTIA_EDITOR
        m_editor.Finalize();
#endif

        // Graphicsが保持する描画提出の借用参照をAssetの解放前に解除
        m_graphics.Finalize();
        LightingLibrary::Finalize();
        m_assets.Finalize();
        m_time.Finalize();
        m_applicationAPI = ApplicationAPI{};

        // JobSystemを使う各Systemが止まり、ワーカー以外から登録されなくなってから停止する
        m_jobs.Finalize();

        // 他の System の終了処理が記録できるよう、ログは最後に終了する
        Profiler::Shutdown();
        m_log.Finalize();
    }

    WindowMessageResult Engine::ProcessMessage(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
    {
        if (message == WM_SIZE && hwnd == m_applicationAPI.GetWindowHandle())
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
        if (editorResult.handled && message != WM_KILLFOCUS && message != WM_SETFOCUS)
            return editorResult;
#endif

        InputSystem::KeyboardHook(message, wParam, lParam);
        WindowMessageResult result;
        result.handled = InputSystem::MouseHook(hwnd, message, wParam, lParam, result.value);
        return result;
    }

    void Engine::FixedUpdate(float deltaTime)
    {
#if HESTIA_EDITOR
        if (!m_editor.GetSession().ShouldUpdate())
            return;
#endif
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
        ECSSystem::Run(ECSProcessPhase::FixedUpdate);
        if (m_gameRuntime != nullptr)
        {
            HE_PROFILE_SCOPE("Script Fixed Update");
            m_gameRuntimeAPI->FixedUpdate(m_gameRuntime);
        }
    }

    void Engine::FrameExecute(float deltaTime)
    {
#if HESTIA_EDITOR
        const bool updateGame = m_editor.GetSession().ShouldUpdate();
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

        // Edit と Pause でも最新の World を描画する。計測の区間はこのブロックで閉じる
        {
            HE_PROFILE_BREAKDOWN(MainBreakdownCategory::ECS);
            HE_PROFILE_SCOPE("ECS PreRender");
            ECSSystem::Run(ECSProcessPhase::PreRender);

            // Transform と構造変更の反映が終わった時点で差分を確定する
            StaticRenderSync::PreRender();
        }
#if HESTIA_EDITOR
        // 固定更新でも使った Step は通常更新が終わってから消費する
        m_editor.GetSession().FinishFrame();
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
            ECSSystem::EndFrame();

            // 反映済みWorldを保存してから、保留されたSceneを切り替える
#if HESTIA_EDITOR
            // Pause中の書き出しはStopでWorldが入れ替わる前に済ませる
            if (m_editor.GetEditorState() == EditorState::Pause)
                SceneSystem::SerializeScene();

            const bool proceed = m_editor.ProcessFileActions(m_applicationAPI);
            if (!proceed)
                m_editor.TakeAction();
            if (proceed && !m_editor.GetSession().ProcessRequests(m_gameRuntime != nullptr))
            {
                if (m_editor.GetEditorState() == EditorState::Edit && m_gameRuntime)
                    SceneSystem::SerializeScene();
                // 切り替えの失敗はSceneSystemがErrorを記録して今のSceneを残すため、終了せずに続ける
                const bool startScripts = m_editor.GetEditorState() != EditorState::Edit;
                bool reloaded = false;
                if (m_gameRuntime)
                    SceneSystem::CheckScene(m_assets.GetDatabase(), *m_gameRuntimeAPI, m_gameRuntime, &reloaded, startScripts);
                if (reloaded)
                    m_editor.ResetWorld();
            }
#else
            // 切り替えの失敗はSceneSystemがErrorを記録して今のSceneを残すため、終了せずに続ける
            SceneSystem::SerializeScene();
            if (m_gameRuntime)
                SceneSystem::CheckScene(m_assets.GetDatabase(), *m_gameRuntimeAPI, m_gameRuntime);
#endif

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
