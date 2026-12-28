/*=============================================================================

 File   : Editor.h
 Desc   : Editor 構成の UI コンテキストと DX12 描画資源を管理する。

------------------------------------------------------------------------------

 Date   : 2026/11/30
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _EDITOR_H_
#define _EDITOR_H_

#include <array>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

#include "Utility/Include/WindowsHeaders.h"
#include <d3d12.h>
#include <wrl/client.h>

#include "Editor/Command/EditorCommandHistory.h"
#include "Editor/EditorFileActions.h"
#include "Editor/EditorImGuiBackend.h"
#include "Editor/EditorSession.h"
#include "Editor/EditorState.h"
#include "Editor/InspectorLayout.h"
#include "Editor/Panel/AssetBrowser.h"
#include "Editor/Panel/GameWindow.h"
#include "Editor/Panel/HierarchyWindow.h"
#include "Editor/Panel/InspectorWindow.h"
#include "Editor/Panel/LightingWindow.h"
#include "Editor/Panel/MaterialEditor.h"
#include "Editor/Profiler/ProfilerWindow.h"
#include "Editor/Panel/SceneWindow.h"
#include "Editor/Remote/EditorRemote.h"
#include "Graphics/OverlayHook.h"
#include "Graphics/RenderTarget.h"
#include "Serialize/SerializedEntity.h"


namespace Hestia
{
    enum class EditorEntityKind;

    struct ApplicationAPI;
    struct RegisteredProcess;
    struct ProcessHandle;
    struct WindowMessageResult;
    class AssetDB;
    class GraphicsSystem;

    /// @brief Inspector に表示する Process の名前と Layout
    struct ProcessInspector
    {
        std::string name;
        InspectorLayout layout;
    };

    /// @brief Win32／DX12 バックエンドと Editor パネルの寿命をまとめる
    class Editor
    {
    public:
        Editor();
        ~Editor();
        Editor(const Editor&) = delete;
        Editor& operator=(const Editor&) = delete;

        /// @brief ImGui の Win32／DX12 バックエンドを初期化し、Graphics へ描画を登録する
        /// @note バックエンドやヒープを作れない場合は Fatal で終了する
        void Initialize(HWND window, ID3D12Device* device, ID3D12CommandQueue* queue,
            DXGI_FORMAT format, int framesInFlight, GraphicsSystem* graphics);
        /// @brief SDK のアイコンアトラスを読み込み、ImGui に登録する。
        /// @pre Initialize の後、初回 Render の前に一度呼ぶ。読み込めない場合は Fatal で終了する
        void LoadAssetBrowserIcons(const std::filesystem::path& path);
        /// @brief ImGui が読み書きするレイアウトの保存先を設定する
        /// @pre Initialize の成功後、初回 Render の前に呼ぶ
        void SetLayoutPath(const std::filesystem::path& path);
        /// @brief Inspector の定義を持つ Process の Layout を登録する
        /// @pre ECS 初期化の成功後、初回 Render の前に一度呼ぶ
        void InitializeProcessInspectors(std::span<const RegisteredProcess> processes);
        /// @brief Process の表示名と Layout を借用する。定義がなければ nullptr
        ProcessInspector* FindProcessInspector(ProcessHandle process) noexcept;
        /// @brief ECS の Process 登録を破棄する前に Layout を解放する
        void ClearProcessInspectors() noexcept;
        /// @brief Edit／Play の手順に Engine の操作とビルドのパスを渡す
        void InitializeSession(const EditorEngineOperations& engine, const std::filesystem::path& sdkRoot,
            const std::filesystem::path& gameProjectRoot, const std::filesystem::path& executableDirectory)
        {
            m_session.Initialize(*this, engine, sdkRoot, gameProjectRoot, executableDirectory);
        }
        /// @brief Edit／Play の遷移とビルドの手順。Engine がフレームの中継に使う
        EditorSession& GetSession() noexcept { return m_session; }
        /// @brief Fileメニューを登録する。AssetDBとStopの復元先はメニューの寿命中に借用する。
        void RegisterFileMenu(const ApplicationAPI& application, AssetDB& database, const AssetGuid& playSourceSceneGuid)
        {
            m_files.RegisterFileMenu(*this, m_window, application, database, playSourceSceneGuid);
        }
        /// @brief 現在の Scene と未保存 Asset の書き出しを予約する
        void Save() { m_files.Save(); }
        /// @brief 別名の Scene と未保存 Asset の書き出しを予約する
        void SaveSceneAs() { m_files.SaveSceneAs(); }
        /// @brief 確定済み World を保存する。Compile は Scene だけを使う
        bool SaveScene() { return m_files.SaveScene(); }
        /// @brief Play の開始前に共通の保存要求を処理する
        bool ProcessSaveRequest() { return m_files.ProcessSaveRequest(); }
        /// @brief 保存・Scene 切り替え・終了を World の確定後に処理する
        bool ProcessFileActions(const ApplicationAPI& application) { return m_files.ProcessFileActions(application); }
        /// @brief Scene を開く操作を予約する
        void OpenScene(std::string_view path) { m_files.OpenScene(path); }
        /// @brief Scene を編集できるか（Edit 中で、ビルド中でなく、Runtime がある）
        bool CanEditScene() const noexcept;
        /// @brief Scene を保存できるか（Play 中でなく、ビルド中でなく、Runtime がある）
        bool CanSaveScene() const noexcept { return m_scriptRuntime && !m_building && m_state != EditorState::Play; }
        /// @brief 専用 Window に Material を開く要求を渡す
        void OpenMaterial(AssetGuid guid);
        void Finalize();
        WindowMessageResult ProcessMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
        /// @brief カメラ提出と ImGui フレーム構築をメインスレッドで実行する
        void PrepareFrame(GraphicsSystem& graphics, bool mainWindowVisible, std::uint64_t profileStepFrameId);

        /// @brief SceneかGameのStats表示が有効か返す
        bool NeedsLiveStats() const { return m_sceneWindow.IsStatsEnabled() || m_gameWindow.IsStatsEnabled(); }

        Vector2 GetGameScreenSize() const { return m_gameWindow.GetScreenSize(); }

        /// @brief パネルの読み取り終了後に操作を World へ反映する
        void ApplyPendingCommands();
        /// @brief Script の照会先を設定する。切断時は Runtime を借用する履歴も破棄する。
        void BindScriptRuntime(const GameRuntimeAPI* api, void* runtime);
        /// @brief Scene の再構築・終了時に選択と履歴を破棄する
        void ResetWorld();
        /// @brief 可逆操作を現在の World に対して予約する
        void EnqueueCommand(std::unique_ptr<IEditorCommand> command, std::string name = {});

        /// @brief フレーム末尾に処理する要求を更新する。同じフレームでは最後の要求を使う。
        void RequestAction(EditorRequest request);
        /// @brief 要求を一件取り出し、保持欄を空にする。
        std::optional<EditorRequest> TakeAction();
        EditorState GetEditorState() const noexcept { return m_state; }
        /// @brief Engine が確定したモードとビルド状態を反映する。
        void SetStatus(EditorState state, bool building) noexcept;
        /// @brief 起動時に確定した Game プロジェクトのビルド可否を反映する。
        void SetCanBuildGame(bool canBuildGame) noexcept;
        /// @brief ツールバーに直近の処理結果を表示する。
        void SetActionMessage(std::string message);

    private:
        friend class HierarchyWindow;

        void CreateHierarchyEntity(EntityHandle parent, EditorEntityKind kind);
        void DuplicateHierarchy(EntityHandle entity);
        void CopyHierarchy(EntityHandle entity);
        void PasteHierarchy(EntityHandle parent);
        void DeleteHierarchy(EntityHandle entity);


        void UpdateWindowFocus();
        bool IsGameDisplayed(bool presentMain) const;
        const SceneViewRequest* GetSceneView(bool presentMain) const;
        bool IsViewportDisplayed(unsigned int viewportId, bool presentMain) const;
        void CheckShortcutKey();
        void DrawToolbar();

        std::unique_ptr<EditorImGuiBackend> m_imgui;   // ImGui と Win32・DX12 の接続。Finalize で決まった順に終了する
        EditorFileActions m_files;                      // 保存・Scene を開く操作・File メニュー・未保存の確認
        EditorSession m_session;                        // Edit／Play の遷移とビルド
        std::string m_layoutPath;
        HWND m_window = nullptr;
        bool m_defaultDockPlaced = false;
        EditorWindow* m_activeWindow = nullptr;
        EditorWindow* m_semiSelectedWindow = nullptr;
        HierarchyWindow m_hierarchy;
        InspectorWindow m_inspector;
        std::unordered_map<std::size_t, ProcessInspector> m_processInspectors;
        GameWindow m_gameWindow;
        SceneWindow m_sceneWindow;
        RenderTarget m_sceneTarget;
        ProfilerWindow m_profilerWindow;
        AssetBrowser m_assetBrowser;
        MaterialEditor m_materialEditor;
        LightingWindow m_lightingWindow;
        EditorCommandHistory m_commands;
        std::vector<SerializedEntity> m_hierarchyClipboard;
        const GameRuntimeAPI* m_scriptAPI = nullptr;
        void* m_scriptRuntime = nullptr;
        EditorState m_state = EditorState::Edit;
        std::optional<EditorRequest> m_request;
        std::string m_actionMessage;
        bool m_building = false;
        bool m_canBuildGame = false;
        EditorRemote m_remote;                          // 外部からの命令の受け口。命令は UI と同じ入口へ流す

        // 命令を UI と同じ入口（状態、File の操作、編集コマンドのキュー）へ流すため、内部を参照させる
        friend class EditorRemote;
    };
}

#endif // _EDITOR_H_
