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
#include "Editor/EditorState.h"
#include "Editor/InspectorLayout.h"
#include "Editor/Panel/AssetBrowser.h"
#include "Editor/Panel/GameWindow.h"
#include "Editor/Panel/HierarchyWindow.h"
#include "Editor/Panel/InspectorWindow.h"
#include "Editor/Panel/MaterialEditor.h"
#include "Editor/Profiler/ProfilerWindow.h"
#include "Editor/Panel/SceneWindow.h"
#include "Editor/Panel/SettingsWindow.h"
#include "Graphics/OverlayHook.h"
#include "Graphics/RenderTarget.h"
#include "Serialize/SerializedEntity.h"

struct ImGuiContext;
struct ImPlotContext;
struct ImGui_ImplDX12_InitInfo;
struct ImGuiViewport;
struct ImVec2;

namespace Hestia
{
    enum class EditorEntityKind;

    struct ApplicationAPI;
    struct RegisteredProcess;
    struct ImGuiSnapshotStorage;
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
        /// @brief Fileメニューを登録する。AssetDBとStopの復元先はメニューの寿命中に借用する。
        void RegisterFileMenu(const ApplicationAPI& application, AssetDB& database, const AssetGuid& playSourceSceneGuid);
        /// @brief 現在の Scene と未保存 Asset の書き出しを予約する
        void Save();
        /// @brief 別名の Scene と未保存 Asset の書き出しを予約する
        void SaveSceneAs();
        /// @brief 確定済み World を保存する。Compile は Scene だけを使う
        bool SaveScene();
        /// @brief Play の開始前に共通の保存要求を処理する
        bool ProcessSaveRequest();
        /// @brief 保存・Scene 切り替え・終了を World の確定後に処理する
        bool ProcessFileActions(const ApplicationAPI& application);
        /// @brief Scene を開く操作を予約する
        void OpenScene(std::string_view path);
        /// @brief 専用 Window に Material を開く要求を渡す
        void OpenMaterial(AssetGuid guid);
        void Finalize();
        WindowMessageResult ProcessMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
        /// @brief カメラ提出と ImGui フレーム構築をメインスレッドで実行する
        void PrepareFrame(GraphicsSystem& graphics, bool mainWindowVisible, std::uint64_t profileStepFrameId);

        /// @brief SceneかGameのStats表示が有効か返す
        bool NeedsLiveStats() const { return m_sceneWindow.IsStatsEnabled() || m_gameWindow.IsStatsEnabled(); }
        /// @brief レンダースレッドのメイン CommandList へ UI と SRV 更新を記録する
        void RecordOverlay(const OverlayContext& context);
        /// @brief 切り離し済みマルチビューポートを描画する
        void PostExecuteOverlay();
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

        static void AllocateSrv(ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE* cpu,
            D3D12_GPU_DESCRIPTOR_HANDLE* gpu);
        static void FreeSrv(ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE cpu,
            D3D12_GPU_DESCRIPTOR_HANDLE gpu);
        void UpdateViewSrv(ID3D12Device* device, std::size_t slot, ID3D12Resource* resource,
            ID3D12Resource*& lastResource);
        static void WrappedCreateWindow(ImGuiViewport* viewport);
        static void WrappedSetWindowSize(ImGuiViewport* viewport, ImVec2 size);
        static void WrappedDestroyWindow(ImGuiViewport* viewport);
        void UpdateWindowFocus();
        bool IsGameDisplayed(bool presentMain) const;
        const SceneViewRequest* GetSceneView(bool presentMain) const;
        bool IsViewportDisplayed(unsigned int viewportId, bool presentMain) const;
        void CheckShortcutKey();
        void DrawToolbar();
        bool CanEditScene() const noexcept;
        bool SaveScene(bool saveAs);
        bool SaveAsset();
        void MarkSceneDirty() noexcept { m_sceneDirty = true; }
        void MarkAssetDirty(AssetGuid guid) { m_unsavedAssets.insert(guid); }

        enum class SaveMode { Current, As };

        static constexpr unsigned int SRV_CAPACITY = 64;

        Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_srvHeap;
        std::array<bool, SRV_CAPACITY> m_srvUsed{};
        unsigned int m_srvStride = 0;
        GraphicsSystem* m_graphics = nullptr;
        ID3D12Resource* m_lastGameResource = nullptr;
        ID3D12Resource* m_lastSceneResource = nullptr;
        D3D12_GPU_DESCRIPTOR_HANDLE m_gameSrv{};
        D3D12_GPU_DESCRIPTOR_HANDLE m_sceneSrv{};
        std::unique_ptr<ImGuiSnapshotStorage> m_snapshots;
        std::size_t m_activeSlotIndex = 0;
        void (*m_origCreateWindow)(ImGuiViewport*) = nullptr;
        void (*m_origSetWindowSize)(ImGuiViewport*, ImVec2) = nullptr;
        void (*m_origDestroyWindow)(ImGuiViewport*) = nullptr;
        void (*m_origRenderWindow)(ImGuiViewport*, void*) = nullptr;
        void (*m_origSwapBuffers)(ImGuiViewport*, void*) = nullptr;
        inline static Editor* s_activeEditor = nullptr;
        ImGuiContext* m_imgui = nullptr;
        ImPlotContext* m_implot = nullptr;
        std::string m_layoutPath;
        HWND m_window = nullptr;
        bool m_defaultDockPlaced = false;
        AssetDB* m_fileMenuDatabase = nullptr;
        const AssetGuid* m_playSourceSceneGuid = nullptr;
        EditorWindow* m_activeWindow = nullptr;
        EditorWindow* m_semiSelectedWindow = nullptr;
        HierarchyWindow m_hierarchy;
        InspectorWindow m_inspector;
        std::unordered_map<std::size_t, ProcessInspector> m_processInspectors;
        GameWindow m_gameWindow;
        SceneWindow m_sceneWindow;
        RenderTarget m_sceneTarget;
        ProfilerWindow m_profilerWindow;
        ImTextureData m_assetBrowserIcons;
        AssetBrowser m_assetBrowser;
        MaterialEditor m_materialEditor;
        SettingsWindow m_settingsWindow;
        EditorCommandHistory m_commands;
        std::vector<SerializedEntity> m_hierarchyClipboard;
        std::unordered_set<AssetGuid, AssetGuid::Hash> m_unsavedAssets;
        std::optional<SaveMode> m_saveRequest;
        std::string m_sceneToOpen;
        bool m_sceneDirty = false;
        bool m_closeRequested = false;
        const GameRuntimeAPI* m_scriptAPI = nullptr;
        void* m_scriptRuntime = nullptr;
        EditorState m_state = EditorState::Edit;
        std::optional<EditorRequest> m_request;
        std::string m_actionMessage;
        bool m_building = false;
        bool m_canBuildGame = false;
    };
}

#endif // _EDITOR_H_
