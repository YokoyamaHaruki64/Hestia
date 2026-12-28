/*=============================================================================

 File   : Editor.cpp
 Desc   : Editor のドック・パネル・ツールバー・ショートカットを組み立てて描画する。

------------------------------------------------------------------------------

 Date   : 2026/11/30
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Profiler/Profiler.h"
#include "Editor/Editor.h"

#include <algorithm>
#include <shellapi.h>
#include <span>
#include <utility>

#include "imgui.h"
#include "imgui_internal.h"
#include "Editor/Command/EntityHierarchyCommands.h"
#include "Editor/InspectorBuilder.h"
#include "Editor/Panel/AssetReferenceField.h"
#include "Application/Include/API/ApplicationAPI.h"
#include "API/EngineAPI.h"
#include "Asset/AssetDB.h"
#include "Asset/AssetSystem.h"
#include "ECS/ECSSystem.h"
#include "Graphics/DX12Types.h"
#include "Graphics/DX12Support.h"
#include "Graphics/GraphicsSystem.h"
#include "Input/InputSystem.h"
#include "Log/Logger.h"
#include "Scene/SceneSystem.h"
#include "Utility/Include/StringUtils.h"
#include "Utility/Include/WinFileSystem.h"


namespace Hestia
{
    namespace
    {

        struct WindowTransition
        {
            std::optional<EditorWindowKind> from;
            std::optional<EditorWindowKind> to;
            EditorWindowState sourceState;
            bool clearHierarchySelection = false;
        };

        constexpr auto ANY_WINDOW = std::nullopt;
        constexpr WindowTransition WINDOW_TRANSITIONS[] = {
            { ANY_WINDOW, EditorWindowKind::Inspector, EditorWindowState::SemiSelect },
            { ANY_WINDOW, EditorWindowKind::AssetBrowser, EditorWindowState::None, true },
            { ANY_WINDOW, ANY_WINDOW, EditorWindowState::None },
        };
    }

    Editor::Editor() = default;
    Editor::~Editor() = default;

    void Editor::Initialize(HWND window, ID3D12Device* device, ID3D12CommandQueue* queue,
        DXGI_FORMAT format, int framesInFlight, GraphicsSystem* graphics)
    {
        assert(device && queue && graphics);

        // ImGui と Win32・DX12 の接続を作り、Graphics へ描画を登録する
        m_imgui = std::make_unique<EditorImGuiBackend>(window, device, queue, format, framesInFlight, *graphics, m_sceneTarget);
        m_window = window;
        DragAcceptFiles(m_window, TRUE);

        // 外部からの命令の受け口を開く。失敗してもリモート操作なしで続ける
        m_remote.Start();
    }

    void Editor::LoadAssetBrowserIcons(const std::filesystem::path& path)
    {
        m_imgui->LoadAssetBrowserIcons(path);
    }
    void Editor::SetLayoutPath(const std::filesystem::path& path)
    {
        std::error_code error;
        std::filesystem::create_directories(path.parent_path(), error);
        if (error)
        {
            Logger::Warning("Could not create the Editor layout directory: " + PathToUtf8(path.parent_path()));
            return;
        }

        // ImGui が終了時の保存まで参照する UTF-8 パスを保持する
        m_layoutPath = PathToUtf8(path);
        ImGui::GetIO().IniFilename = m_layoutPath.c_str();
    }

    bool Editor::CanEditScene() const noexcept
    {
        return m_state == EditorState::Edit && !m_building && m_scriptRuntime;
    }

    void Editor::OpenMaterial(AssetGuid guid)
    {
        m_materialEditor.RequestOpen(guid);
    }

    void Editor::InitializeProcessInspectors(std::span<const RegisteredProcess> processes)
    {
        // ECS が発行した Handle を使い、定義がある Process の Layout を一度構築する
        for (const auto& process : processes)
        {
            if (process.buildInspector)
                m_processInspectors.try_emplace(process.handle.index,
                    ProcessInspector{ std::string{ process.name }, process.buildInspector(InspectorBuilder{ *this }) });
        }
    }

    ProcessInspector* Editor::FindProcessInspector(ProcessHandle process) noexcept
    {
        const auto entry = m_processInspectors.find(process.index);
        return entry == m_processInspectors.end() ? nullptr : &entry->second;
    }

    void Editor::ClearProcessInspectors() noexcept
    {
        m_processInspectors.clear();
    }

    void Editor::Finalize()
    {
        // 新しい命令が届かないよう受け口を先に閉じ、パネルと履歴を片付け、最後に ImGui を決まった順で終了する
        m_remote.Stop();
        if (m_window)
            DragAcceptFiles(std::exchange(m_window, nullptr), FALSE);
        m_session.Finalize();
        ResetWorld();
        m_hierarchyClipboard.clear();
        m_activeWindow = nullptr;
        m_semiSelectedWindow = nullptr;
        m_assetBrowser = {};
        m_materialEditor = {};
        m_lightingWindow = {};
        m_files = {};
        m_hierarchy = {};
        m_inspector = {};
        m_profilerWindow = {};
        m_defaultDockPlaced = false;
        m_imgui.reset();
        m_gameWindow = {};
        m_sceneWindow = {};
    }
    WindowMessageResult Editor::ProcessMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
    {
        if (message == WM_CLOSE && window == m_window)
        {
            m_files.RequestClose();
            return { true, 0 };
        }
        if (message == WM_DROPFILES && window == m_window)
        {
            // プラットフォームウィンドウへは登録せず、メイン HWND のクライアント座標だけを受け取る
            auto drop = reinterpret_cast<HDROP>(wParam);
            POINT point{};
            if (m_files.GetDatabase() && CanEditScene() && DragQueryPoint(drop, &point) && ClientToScreen(window, &point))
            {
                std::vector<std::filesystem::path> paths;
                const auto count = DragQueryFileW(drop, UINT_MAX, nullptr, 0);
                paths.reserve(count);
                for (UINT i = 0; i < count; ++i)
                {
                    const auto size = DragQueryFileW(drop, i, nullptr, 0);
                    std::wstring path(size + 1, L'\0');
                    path.resize(DragQueryFileW(drop, i, path.data(), size + 1));
                    if (!path.empty())
                        paths.emplace_back(std::move(path));
                }
                if (!paths.empty())
                    m_assetBrowser.AcceptExplorerDrop({ static_cast<float>(point.x), static_cast<float>(point.y) },
                        std::move(paths), *m_files.GetDatabase(), m_commands);
            }
            DragFinish(drop);
            return { true, 0 };
        }

        const auto result = m_imgui ? m_imgui->ProcessMessage(window, message, wParam, lParam) : 0;
        return { result != 0, result };
    }

    void Editor::PrepareFrame(GraphicsSystem& graphics, bool mainWindowVisible, std::uint64_t profileStepFrameId)
    {
        HE_PROFILE_BREAKDOWN(MainBreakdownCategory::EditorUI);

        // 表示中のビューに合わせてカメラと描画先のリサイズを Graphics へ提出する
        const auto game = graphics.GetGameCameraSubmission();
        if (IsGameDisplayed(mainWindowVisible))
            graphics.SubmitCamera(game);

        // Scene ビューは独自の背景を持たず、ゲームカメラから背景と影の設定を借りる
        if (const auto* scene = GetSceneView(mainWindowVisible))
        {
            if (m_sceneTarget.Resize(static_cast<int>(scene->size.x), static_cast<int>(scene->size.y)))
            {
                auto sceneCamera = scene->camera;
                sceneCamera.shadowDistance = game.camera.shadowDistance;
                sceneCamera.cascadeCount = game.camera.cascadeCount;
                sceneCamera.cascadeEndFractions = game.camera.cascadeEndFractions;
                CameraSubmission submission{ &m_sceneTarget, sceneCamera, game.clearMode, game.backgroundMaterial, false };
#if HESTIA_PROFILE_COUNTERS
                submission.name = "Scene";
#endif
                graphics.SubmitCamera(submission);
            }
        }

        // 主画面と切り離し先の DrawData を構築する
        m_imgui->BeginFrame();
        DrawToolbar();
        const auto dockSpace = ImGui::DockSpaceOverViewport(0, nullptr, ImGuiDockNodeFlags_PassthruCentralNode);
        auto gameDock = dockSpace;
        ImGuiID browserDock = 0;
        if (!std::exchange(m_defaultDockPlaced, true))
        {
            // 初回だけ Game 領域を下に分割し、保存済みのドック設定は引き継ぐ
            const auto* dock = ImGui::DockBuilderGetCentralNode(dockSpace);
            if (dock && !dock->IsSplitNode() &&
                !ImGui::FindWindowSettingsByID(ImHashStr(AssetBrowser::WINDOW_NAME)))
                ImGui::DockBuilderSplitNode(dock->ID, ImGuiDir_Down, 0.28f, &browserDock, &gameDock);
        }
        ImGui::SetNextWindowDockID(gameDock, ImGuiCond_FirstUseEver);
        {
            HE_PROFILE_SCOPE("GameWindow");
            m_gameWindow.Draw(m_imgui->GetGameSrv().ptr, graphics.GetGameRenderTarget());
        }
        ImGui::SetNextWindowDockID(gameDock, ImGuiCond_FirstUseEver);
        {
            HE_PROFILE_SCOPE("SceneWindow");
            m_sceneWindow.Draw(m_imgui->GetSceneSrv().ptr, &m_sceneTarget);
        }
        if (m_files.GetDatabase())
        {
            if (browserDock)
                ImGui::SetNextWindowDockID(browserDock, ImGuiCond_FirstUseEver);
            {
                HE_PROFILE_SCOPE("AssetBrowser");
                m_assetBrowser.Draw(*this, *m_files.GetDatabase(), m_commands, CanEditScene(), m_imgui->GetAssetBrowserIcons());
            }
        }

        // Hierarchy の入力を確定してから Inspector に対象を渡す
        const bool editing = !m_building && m_scriptRuntime != nullptr;
        const bool sceneEditing = CanEditScene();
        {
            HE_PROFILE_SCOPE("Hierarchy");
            m_hierarchy.Draw(*this, m_commands, editing, sceneEditing);
        }
        {
            HE_PROFILE_SCOPE("Inspector");
            m_inspector.Draw(*this, m_hierarchy.GetSelection(), m_commands, m_scriptAPI, m_scriptRuntime, editing, sceneEditing);
        }
        {
            HE_PROFILE_SCOPE("ProfilerWindow");
            if (m_profilerWindow.Draw(m_state, profileStepFrameId))
                RequestAction(EditorState::Pause);
        }
        if (m_files.GetDatabase())
        {
            HE_PROFILE_SCOPE("MaterialEditor");
            m_materialEditor.Draw(*m_files.GetDatabase(), m_commands, CanEditScene());
            m_lightingWindow.Draw(m_commands, CanEditScene());
        }

        UpdateWindowFocus();
        CheckShortcutKey();

        // 外部からの命令は、UI の操作と同じくこのフレームの要求として後段で処理させる
        m_remote.Process(*this);
        m_imgui->Render();

        // メッセージ配送とゲームの更新に、今フレームの入力所有を引き継ぐ
        const auto& io = ImGui::GetIO();
        const bool sceneInput = m_sceneWindow.HasCameraInput();
        InputSystem::SetEditorCapture(io.WantCaptureMouse || sceneInput, io.WantCaptureKeyboard || sceneInput);

        // 切り離したウィンドウを更新し、レンダースレッドへ渡す描画データを確定する
        m_imgui->FinishFrame(mainWindowVisible);
    }

    void Editor::RequestAction(EditorRequest request)
    {
        m_request = request;
    }

    std::optional<EditorRequest> Editor::TakeAction()
    {
        return std::exchange(m_request, std::nullopt);
    }

    void Editor::SetStatus(EditorState state, bool building) noexcept
    {
        m_state = state;
        m_building = building;
    }

    void Editor::SetActionMessage(std::string message)
    {
        m_actionMessage = std::move(message);
    }

    void Editor::SetCanBuildGame(bool canBuildGame) noexcept
    {
        m_canBuildGame = canBuildGame;
    }

    void Editor::DrawToolbar()
    {
        const auto& style = ImGui::GetStyle();
        const float buttonSize = ImGui::GetFrameHeight();
        const float toolbarHeight = buttonSize + style.WindowPadding.y * 2.0f;
        if (ImGui::BeginViewportSideBar("##EditorToolbar", ImGui::GetMainViewport(), ImGuiDir_Up, toolbarHeight,
            ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
            ImGuiWindowFlags_NoBringToFrontOnFocus))
        {
            // CompileとSettingsは左、再生ボタンは同じ幅で中央に並べる
            const bool editing = m_state == EditorState::Edit;
            const bool paused = m_state == EditorState::Pause;
            ImGui::BeginDisabled(!editing || m_building || !m_canBuildGame);
            if (ImGui::Button("Compile"))
                RequestAction(EditorAction::Compile);
            ImGui::EndDisabled();
            ImGui::SameLine();

            const float groupWidth = buttonSize * 3.0f + style.ItemSpacing.x * 2.0f;
            ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), (ImGui::GetWindowWidth() - groupWidth) * 0.5f));

            enum class Icon { Play, Stop, Pause, Step };
            const auto drawButton = [&](const char* label, Icon icon, bool enabled, bool selected, EditorRequest request)
            {
                ImGui::PushID(label);
                ImGui::BeginDisabled(!enabled || m_building);
                if (selected)
                    ImGui::PushStyleColor(ImGuiCol_Button, style.Colors[ImGuiCol_ButtonActive]);
                if (ImGui::Button("##Action", { buttonSize, buttonSize }))
                    RequestAction(request);
                if (selected)
                    ImGui::PopStyleColor();

                // アイコンはボタン中央を基準に描き、フォントの記号幅に依存しない
                const auto min = ImGui::GetItemRectMin();
                const auto max = ImGui::GetItemRectMax();
                const ImVec2 center{ (min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f };
                const float radius = buttonSize * 0.23f;
                const auto color = ImGui::GetColorU32(ImGuiCol_Text);
                auto* draw = ImGui::GetWindowDrawList();
                const auto rectangle = [&](float left, float right)
                {
                    draw->AddRectFilled({ center.x + radius * left, center.y - radius },
                        { center.x + radius * right, center.y + radius }, color);
                };
                if (icon == Icon::Stop)
                    rectangle(-1.0f, 1.0f);
                else if (icon == Icon::Pause)
                {
                    rectangle(-0.9f, -0.25f);
                    rectangle(0.25f, 0.9f);
                }
                else
                {
                    if (icon == Icon::Step)
                        rectangle(-1.2f, -0.8f);
                    const float left = icon == Icon::Step ? -0.4f : -0.75f;
                    draw->AddTriangleFilled({ center.x + radius * left, center.y - radius },
                        { center.x + radius, center.y }, { center.x + radius * left, center.y + radius }, color);
                }
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("%s", label);
                ImGui::PopID();
            };
            drawButton(editing ? "Play" : "Stop", editing ? Icon::Play : Icon::Stop, true, false,
                editing ? EditorState::Play : EditorState::Edit);
            ImGui::SameLine();
            drawButton(paused ? "Resume" : "Pause", Icon::Pause, !editing, paused,
                paused ? EditorState::Play : EditorState::Pause);
            ImGui::SameLine();
            drawButton("Step", Icon::Step, paused, false, EditorAction::Step);

            if (m_building || !m_actionMessage.empty())
            {
                ImGui::SameLine();
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(m_building ? "Building Game..." : m_actionMessage.c_str());
            }
        }
        ImGui::End();
    }

    bool Editor::IsGameDisplayed(bool presentMain) const
    {
        return IsViewportDisplayed(m_gameWindow.GetViewportId(), presentMain);
    }

    const SceneViewRequest* Editor::GetSceneView(bool presentMain) const
    {
        const auto& request = m_sceneWindow.GetRequest();
        return request && IsViewportDisplayed(request->viewportId, presentMain) ? &*request : nullptr;
    }

    bool Editor::IsViewportDisplayed(unsigned int viewportId, bool presentMain) const
    {
        // 切り離しと再ドックで Viewport の寿命が変わるため、ID で引き直す
        const auto* viewport = ImGui::FindViewportByID(viewportId);
        if (!viewport)
            return false;
        if (viewport == ImGui::GetMainViewport())
            return presentMain;

        const auto window = static_cast<HWND>(viewport->PlatformHandleRaw);
        return window && IsWindowVisible(window) && !IsIconic(window);
    }

    void Editor::ApplyPendingCommands()
    {
        // Win32 の確認は ImGui の描画を終えてから出し、同意を得た操作だけ予約する
        if (auto request = m_assetBrowser.TakeDeleteRequest(); request && CanEditScene())
        {
            auto message = L"Move this item to the Recycle Bin?\n\n" + PathFromUtf8(request->path).wstring();
            if (request->folder)
                message += L"\n\nAll files and folders inside will also be moved.";
            if (MessageBoxW(m_window, message.c_str(), L"Delete Asset", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES)
                m_commands.Enqueue(std::move(request->command), "Delete Asset");
        }
        const auto revision = m_files.GetDatabase() ? m_files.GetDatabase()->GetRevision() : 0;
        m_commands.ApplyPending([this](AssetGuid guid)
        {
            if (guid)
                m_files.MarkAssetDirty(guid);
            else if (CanEditScene())
                m_files.MarkSceneDirty();
        });

        // 削除コマンドが登録を外した項目は、編集済み Asset の集合からも外す
        if (m_files.GetDatabase() && m_files.GetDatabase()->GetRevision() != revision)
            m_files.ForgetUnregisteredAssets();

    }

    void Editor::BindScriptRuntime(const GameRuntimeAPI* api, void* runtime)
    {
        if (!api)
            ResetWorld();
        m_scriptAPI = api;
        m_scriptRuntime = runtime;
    }

    void Editor::ResetWorld()
    {
        m_files.ClearSceneDirty();
        m_hierarchy.Reset();
        m_assetBrowser.ResetSelection();
        m_inspector.Reset();
        m_commands.Reset();
    }

    void Editor::EnqueueCommand(std::unique_ptr<IEditorCommand> command, std::string name)
    {
        m_commands.EnqueueSceneEdit(std::move(command), std::move(name));
    }

    void Editor::CreateHierarchyEntity(EntityHandle parent, EditorEntityKind kind)
    {
        auto select = [this](EntityHandle created) { m_hierarchy.SelectCreated(created); };
        const char* commandName = "Create Entity";
        switch (kind)
        {
        case EditorEntityKind::Empty: break;
        case EditorEntityKind::Canvas: commandName = "Create Canvas"; break;
        case EditorEntityKind::UIImage: commandName = "Create UI Image"; break;
        case EditorEntityKind::UI: commandName = "Create UI"; break;
        case EditorEntityKind::DirectionalLight: commandName = "Create Directional Light"; break;
        case EditorEntityKind::Volume: commandName = "Create Volume"; break;
        }
        EnqueueCommand(std::make_unique<CreateEntityCmd>(parent, m_commands, select, kind), commandName);
    }

    void Editor::DuplicateHierarchy(EntityHandle entity)
    {
        auto select = [this](EntityHandle created) { m_hierarchy.SelectCreated(created); };
        EnqueueCommand(std::make_unique<DuplicateEntitiesCmd>(std::vector{ entity }, m_commands,
            *m_scriptAPI, m_scriptRuntime, select), "Duplicate Entity");
    }

    void Editor::CopyHierarchy(EntityHandle entity)
    {
        if (!entity.IsValid())
            return;
        if (auto data = SceneSystem::CaptureEntityHierarchies(std::span{ &entity, 1 }))
            m_hierarchyClipboard = std::move(*data);
    }

    void Editor::PasteHierarchy(EntityHandle parent)
    {
        if (m_hierarchyClipboard.empty())
            return;

        // 実行待ちの間に Clipboard が更新されても、この貼り付けの内容を保持する
        auto select = [this](EntityHandle created) { m_hierarchy.SelectCreated(created); };
        EnqueueCommand(std::make_unique<PasteEntitiesCmd>(m_hierarchyClipboard, parent, m_commands,
            *m_scriptAPI, m_scriptRuntime, select), "Paste Entities");
    }

    void Editor::DeleteHierarchy(EntityHandle entity)
    {
        if (entity.IsValid())
            EnqueueCommand(std::make_unique<DeleteEntitiesCmd>(std::vector{ entity }, m_commands,
                *m_scriptAPI, m_scriptRuntime), "Delete Entity");
    }

    void Editor::CheckShortcutKey()
    {
        constexpr auto route = ImGuiInputFlags_RouteGlobal;
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_S, route))
            SaveSceneAs();
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_S, route))
            Save();

        // 入力欄の書きかけの文字は、その欄自身の履歴で戻す
        if (m_building || !m_scriptRuntime || ImGui::GetIO().WantTextInput)
            return;
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Z, route))
            m_commands.RequestUndo();
        const bool redo = ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Y, route);
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z, route) || redo)
            m_commands.RequestRedo();

        if (!CanEditScene() || ImGui::IsAnyItemActive())
            return;

        // 階層と Asset Browser は同じ Delete キーをアクティブなパネルへ配送する
        if (m_activeWindow == &m_hierarchy)
        {
            const auto entity = m_hierarchy.GetSelection();
            if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_C, route))
                CopyHierarchy(entity);
            if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_V, route))
                PasteHierarchy(entity);
            if (ImGui::IsKeyPressed(ImGuiKey_Delete, false))
                DeleteHierarchy(entity);
            return;
        }
        if (m_activeWindow != &m_assetBrowser || !m_files.GetDatabase())
            return;
        if (ImGui::IsKeyPressed(ImGuiKey_F2, false))
            m_assetBrowser.RenameSelection();
        if (ImGui::IsKeyPressed(ImGuiKey_Delete, false))
            m_assetBrowser.DeleteSelection(*m_files.GetDatabase());
    }

    void Editor::UpdateWindowFocus()
    {
        // Asset タイルの押下からドロップ確定までは、Inspector の Entity 選択を維持する
        const auto* payload = ImGui::GetDragDropPayload();
        if (m_assetBrowser.IsHoldingAssetTile() || (payload && payload->IsDataType(ASSET_PAYLOAD)))
            return;

        // 同じパネルの子領域へ移った場合は、対象と準選択をそのまま使う
        EditorWindow* windows[] = { &m_gameWindow, &m_sceneWindow, &m_hierarchy, &m_inspector, &m_assetBrowser, &m_profilerWindow,
            &m_materialEditor, &m_lightingWindow };
        const auto found = std::ranges::find_if(windows, &EditorWindow::HasFocus);
        auto* next = found != std::end(windows) ? *found : nullptr;
        if (next == m_activeWindow)
            return;

        // 遷移元と先から、表示状態と選択解除の方針をまとめて得る
        const auto rule = std::ranges::find_if(WINDOW_TRANSITIONS, [&](const auto& entry)
        {
            return (!entry.from || (m_activeWindow && entry.from == m_activeWindow->m_kind)) &&
                (!entry.to || (next && entry.to == next->m_kind));
        });

        // Inspector から準選択中のパネルに戻るときは、その対象を保ったまま Select に戻す
        auto* previousSemi = std::exchange(m_semiSelectedWindow, nullptr);
        if (previousSemi && previousSemi != next)
            previousSemi->SetState(EditorWindowState::None);
        if (m_activeWindow)
        {
            m_activeWindow->SetState(rule->sourceState);
            if (rule->sourceState == EditorWindowState::SemiSelect)
                m_semiSelectedWindow = m_activeWindow;
        }
        if (rule->clearHierarchySelection)
            m_hierarchy.ResetSelection();
        if (next)
            next->SetState(EditorWindowState::Select);
        m_activeWindow = next;
    }
}
