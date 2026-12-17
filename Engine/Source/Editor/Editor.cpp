/*=============================================================================

 File   : Editor.cpp
 Desc   : ImGui／ImPlot を初期化し、Editor のドックとパネルを描画する。

------------------------------------------------------------------------------

 Date   : 2026/11/30
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Profiler/Profiler.h"
#include "Editor/Editor.h"

#include <algorithm>
#include <commctrl.h>
#include <cstring>
#include <exception>
#include <shellapi.h>
#include <span>
#include <utility>

#include "imgui.h"
#include "imgui_internal.h"
#include "backends/imgui_impl_dx12.h"
#include "backends/imgui_impl_win32.h"
#include "implot.h"
#include "Editor/Command/EntityHierarchyCommands.h"
#include "Editor/InspectorBuilder.h"
#include "Editor/Panel/AssetReferenceField.h"
#include "Application/Include/ApplicationAPI.h"
#include "API/EngineAPI.h"
#include "Asset/AssetDB.h"
#include "Asset/AssetSystem.h"
#include "Asset/ModelImporter.h"
#include "DirectXTex/DirectXTex.h"
#include "ECS/ECSSystem.h"
#include "Graphics/DX12Object.h"
#include "Graphics/DX12Support.h"
#include "Graphics/GraphicsSystem.h"
#include "Input/InputSystem.h"
#include "Log/Logger.h"
#include "Scene/SceneSystem.h"
#include "Utility/Include/StringUtils.h"
#include "Utility/Include/WinFileSystem.h"

#pragma comment(lib, "Comctl32.lib")
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(
    HWND window, UINT message, WPARAM wParam, LPARAM lParam);

namespace Hestia
{
    namespace
    {
        constexpr const wchar_t* SCENE_EXTENSIONS[] = { L"scene" };
        constexpr const wchar_t* MODEL_EXTENSIONS[] = { L"fbx", L"obj", L"gltf", L"glb" };

        struct WindowTransition
        {
            std::optional<EditorWindowKind> m_from;
            std::optional<EditorWindowKind> m_to;
            EditorWindowState m_sourceState;
            bool m_clearHierarchySelection = false;
        };

        constexpr auto ANY_WINDOW = std::nullopt;
        constexpr WindowTransition WINDOW_TRANSITIONS[] = {
            { ANY_WINDOW, EditorWindowKind::Inspector, EditorWindowState::SemiSelect },
            { ANY_WINDOW, EditorWindowKind::AssetBrowser, EditorWindowState::None, true },
            { ANY_WINDOW, ANY_WINDOW, EditorWindowState::None },
        };

        int ConfirmUnsavedChanges(HWND parent, const wchar_t* title, const wchar_t* question)
        {
            // 保存・破棄・中止をボタン名で示し、既定は Cancel にする
            const TASKDIALOG_BUTTON buttons[] = {
                { IDYES, L"Save" },
                { IDNO, L"Don't Save" },
                { IDCANCEL, L"Cancel" },
            };
            TASKDIALOGCONFIG dialog{};
            dialog.cbSize = sizeof(dialog);
            dialog.hwndParent = parent;
            dialog.pszWindowTitle = title;
            dialog.pszMainInstruction = question;
            dialog.pszMainIcon = TD_WARNING_ICON;
            dialog.cButtons = ARRAYSIZE(buttons);
            dialog.pButtons = buttons;
            dialog.nDefaultButton = IDCANCEL;

            int answer = IDCANCEL;
            if (FAILED(TaskDialogIndirect(&dialog, &answer, nullptr, nullptr)))
            {
                Logger::Error("Could not show the unsaved changes dialog");
                return IDCANCEL;
            }
            return answer;
        }

        class EditorOverlayHook final : public IOverlayHook
        {
        public:
            explicit EditorOverlayHook(Editor& editor) : m_editor(editor) {}

            void RecordMain(const OverlayContext& context) override
            {
                m_editor.RecordOverlay(context);
            }

            void PostExecute() override
            {
                m_editor.PostExecuteOverlay();
            }

        private:
            Editor& m_editor;
        };

        std::string SelectAssetFile(WinFileSystem::DialogMode mode, const std::filesystem::path& root,
            std::span<const wchar_t* const> extensions)
        {
            std::filesystem::path selected;
            if (!WinFileSystem::ShowDialog(mode, root, extensions, selected))
                return {};

            // 選択されたファイルを Asset ルート相対のパスに変換する
            std::error_code error;
            const auto relative = std::filesystem::relative(selected, root, error);
            if (error || relative.empty() || relative.has_root_path() || *relative.begin() == L"..")
            {
                Logger::Warning("Choose a file inside the Asset root");
                return {};
            }

            return PathToUtf8(relative);
        }
    }

    struct ImGuiDrawDataCopy
    {
        ImDrawData m_drawData{};

        ImGuiDrawDataCopy() = default;
        ~ImGuiDrawDataCopy() { Clear(); }
        ImGuiDrawDataCopy(const ImGuiDrawDataCopy&) = delete;
        ImGuiDrawDataCopy& operator=(const ImGuiDrawDataCopy&) = delete;
        ImGuiDrawDataCopy(ImGuiDrawDataCopy&& other) noexcept : m_drawData(other.m_drawData)
        {
            other.m_drawData.CmdLists.Data = nullptr;
            other.m_drawData.CmdLists.Size = 0;
            other.m_drawData.CmdLists.Capacity = 0;
            other.m_drawData.Clear();
        }
        ImGuiDrawDataCopy& operator=(ImGuiDrawDataCopy&& other) noexcept
        {
            if (this != &other)
            {
                Clear();
                m_drawData = other.m_drawData;
                other.m_drawData.CmdLists.Data = nullptr;
                other.m_drawData.CmdLists.Size = 0;
                other.m_drawData.CmdLists.Capacity = 0;
                other.m_drawData.Clear();
            }
            return *this;
        }

        void Clear()
        {
            for (ImDrawList* list : m_drawData.CmdLists)
                IM_DELETE(list);
            m_drawData.CmdLists.clear();
            m_drawData.Clear();
        }

        void CopyFrom(const ImDrawData* source)
        {
            Clear();
            if (!source || !source->Valid)
                return;

            m_drawData.Valid = source->Valid;
            m_drawData.FrameCount = source->FrameCount;
            m_drawData.DisplayPos = source->DisplayPos;
            m_drawData.DisplaySize = source->DisplaySize;
            m_drawData.FramebufferScale = source->FramebufferScale;
            m_drawData.OwnerViewport = nullptr;
            m_drawData.Textures = nullptr;

            for (const ImDrawList* sourceList : source->CmdLists)
            {
                ImDrawList* copy = sourceList->CloneOutput();
                for (ImDrawCmd& cmd : copy->CmdBuffer)
                    cmd.TexRef = ImTextureRef(cmd.GetTexID());
                m_drawData.AddDrawList(copy);
            }
        }
    };

    struct ImGuiSubViewportSnapshot
    {
        ImGuiViewportFlags m_flags = 0;
        void* m_rendererUserData = nullptr;
        ImGuiDrawDataCopy m_drawData;
    };

    struct ImGuiFrameSnapshot
    {
        bool m_hasMain = false;
        void* m_mainRendererUserData = nullptr;
        ImGuiDrawDataCopy m_mainDrawData;
        std::vector<ImGuiSubViewportSnapshot> m_subViewports;
    };

    struct ImGuiSnapshotStorage
    {
        std::array<ImGuiFrameSnapshot, DX12_FRAME_COUNT> m_frames;
    };

    Editor::Editor() = default;
    Editor::~Editor() = default;

    bool Editor::Initialize(HWND window, ID3D12Device* device, ID3D12CommandQueue* queue,
        DXGI_FORMAT format, int framesInFlight, GraphicsSystem* graphics)
    {
        if (!device || !queue || !graphics)
            return false;

        // Scene 用 Descriptor から独立させ、切り離したウィンドウとも同じ UI 用ヒープを使う
        D3D12_DESCRIPTOR_HEAP_DESC heapDesc{};
        heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        heapDesc.NumDescriptors = SRV_CAPACITY;
        heapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        if (FAILED(device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(m_srvHeap.GetAddressOf()))))
        {
            Logger::Error("Could not create the Editor SRV heap");
            return false;
        }
        m_srvStride = device->GetDescriptorHandleIncrementSize(heapDesc.Type);
        // ヒープの先頭は Game と Scene の各 SRV に予約し、固定ハンドル確定後に Null SRV で初期化する
        m_srvUsed[0] = true;
        m_srvUsed[1] = true;
        m_lastGameResource = nullptr;
        m_lastSceneResource = nullptr;
        const auto gpuStart = m_srvHeap->GetGPUDescriptorHandleForHeapStart();
        m_gameSrv = gpuStart;
        m_sceneSrv = { gpuStart.ptr + m_srvStride };
        UpdateViewSrv(device, 0, nullptr, m_lastGameResource);
        UpdateViewSrv(device, 1, nullptr, m_lastSceneResource);

        // メインの HWND に Win32 バックエンドを結び、外部ウィンドウの管理も委ねる
        IMGUI_CHECKVERSION();
        m_imgui = ImGui::CreateContext();
        m_implot = ImPlot::CreateContext();
        auto& io = ImGui::GetIO();
        io.ConfigFlags |= ImGuiConfigFlags_DockingEnable | ImGuiConfigFlags_ViewportsEnable;
        io.IniFilename = nullptr;
        if (!ImGui_ImplWin32_Init(window))
        {
            Logger::Error("Could not initialize the ImGui Win32 backend");
            Finalize();
            return false;
        }

        // 主画面と Viewport は、同じ Device と Direct Queue に描画を送る
        ImGui_ImplDX12_InitInfo info{};
        info.Device = device;
        info.CommandQueue = queue;
        info.NumFramesInFlight = framesInFlight;
        info.RTVFormat = format;
        info.DSVFormat = DXGI_FORMAT_UNKNOWN;
        info.UserData = this;
        info.SrvDescriptorHeap = m_srvHeap.Get();
        info.SrvDescriptorAllocFn = &Editor::AllocateSrv;
        info.SrvDescriptorFreeFn = &FreeSrv;
        if (!ImGui_ImplDX12_Init(&info))
        {
            Logger::Error("Could not initialize the ImGui Direct3D 12 backend");
            Finalize();
            return false;
        }

        // マルチビューポートの破棄・サイズ変更は描画待ち後に回し、描画関数自体は保存してレンダー側で呼ぶ
        auto& platformIO = ImGui::GetPlatformIO();
        m_origCreateWindow = platformIO.Renderer_CreateWindow;
        m_origSetWindowSize = platformIO.Renderer_SetWindowSize;
        m_origDestroyWindow = platformIO.Renderer_DestroyWindow;
        m_origRenderWindow = platformIO.Renderer_RenderWindow;
        m_origSwapBuffers = platformIO.Renderer_SwapBuffers;
        s_activeEditor = this;
        platformIO.Renderer_CreateWindow = &Editor::WrappedCreateWindow;
        platformIO.Renderer_SetWindowSize = &Editor::WrappedSetWindowSize;
        platformIO.Renderer_DestroyWindow = &Editor::WrappedDestroyWindow;

        m_snapshots = std::make_unique<ImGuiSnapshotStorage>();
        m_window = window;
        m_graphics = graphics;
        m_graphics->AddOverlayHook(std::make_unique<EditorOverlayHook>(*this));
        DragAcceptFiles(m_window, TRUE);
        return true;
    }

    bool Editor::LoadAssetBrowserIcons(const std::filesystem::path& path)
    {
        // SDK 側の PNG を起動時に読み込み、アトラスの差し替えを反映する
        DirectX::ScratchImage decoded;
        if (FAILED(DirectX::LoadFromWICFile(path.c_str(),
            DirectX::WIC_FLAGS_FORCE_RGB | DirectX::WIC_FLAGS_IGNORE_SRGB, nullptr, decoded)))
        {
            Logger::Error("Could not decode Asset Browser icons: " + PathToUtf8(path));
            return false;
        }

        // RGBA の画素を ImGui に登録し、最初の描画時の転送と SRV 割り当てを既存バックエンドに任せる
        constexpr int width = AssetBrowser::ICON_CELL_SIZE * AssetBrowser::ICON_COLUMNS;
        constexpr int height = AssetBrowser::ICON_CELL_SIZE * AssetBrowser::ICON_ROWS;
        const auto* image = decoded.GetImage(0, 0, 0);
        if (!image || image->width != width || image->height != height ||
            image->format != DXGI_FORMAT_R8G8B8A8_UNORM)
        {
            Logger::Error("Asset Browser icon atlas must match the RGBA8 icon grid: " + PathToUtf8(path));
            return false;
        }
        m_assetBrowserIcons.Create(ImTextureFormat_RGBA32, width, height);
        m_assetBrowserIcons.UseColors = true;
        const std::size_t pitch = m_assetBrowserIcons.GetPitch();
        for (int row = 0; row < height; ++row)
            std::memcpy(m_assetBrowserIcons.GetPixelsAt(0, row), image->pixels + row * image->rowPitch, pitch);
        ImGui::RegisterUserTexture(&m_assetBrowserIcons);
        return true;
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

    void Editor::RegisterFileMenu(const ApplicationAPI& application, AssetDB& database, const AssetGuid& playSourceSceneGuid)
    {
        // 登録先のWindowはEditorの破棄前にコールバックを解放する
        m_fileMenuDatabase = &database;
        m_playSourceSceneGuid = &playSourceSceneGuid;

        // Scene の読み込みと保存は、メニューからフレーム末尾の処理を予約する
        const bool openRegistered = application.RegisterMenuItem("File/OpenScene...", [](void* context)
        {
            const auto editor = static_cast<Editor*>(context);
            if (!editor->CanEditScene())
                return;
            const auto path = SelectAssetFile(WinFileSystem::DialogMode::OpenFile,
                editor->m_fileMenuDatabase->SourcePath("."), SCENE_EXTENSIONS);
            if (!path.empty())
                editor->OpenScene(path);
        }, this);
        const bool saveRegistered = application.RegisterMenuItem("File/Save", [](void* context)
        {
            static_cast<Editor*>(context)->Save();
        }, this);
        const bool saveAsRegistered = application.RegisterMenuItem("File/Save Scene As...", [](void* context)
        {
            const auto editor = static_cast<Editor*>(context);
            editor->SaveSceneAs();
        }, this);
        if (!openRegistered || !saveRegistered || !saveAsRegistered)
            Logger::Warning("Could not register Scene menu items");

        const bool importRegistered = application.RegisterMenuItem("File/Import Model...", [](void* context)
        {
            const auto editor = static_cast<Editor*>(context);
            if (!editor->CanEditScene())
                return;
            auto& database = *editor->m_fileMenuDatabase;
            const auto path = SelectAssetFile(WinFileSystem::DialogMode::OpenFile,
                database.SourcePath("."), MODEL_EXTENSIONS);
            if (!path.empty())
                ModelImporter::Import(database.SourcePath(path), database);
        }, this);
        if (!importRegistered)
            Logger::Warning("Could not register Import Model menu item");
    }

    bool Editor::CanEditScene() const noexcept
    {
        return m_state == EditorState::Edit && !m_building && m_scriptRuntime;
    }

    void Editor::Save()
    {
        if (CanEditScene())
            m_saveRequest = SaveMode::Current;
    }

    void Editor::SaveSceneAs()
    {
        if (m_scriptRuntime && !m_building && m_state != EditorState::Play)
            m_saveRequest = SaveMode::As;
    }

    bool Editor::SaveScene()
    {
        return SaveScene(false);
    }

    bool Editor::SaveScene(bool saveAs)
    {
        if (!m_scriptRuntime || m_building || m_state == EditorState::Play)
            return false;

        // 通常保存は現行 Scene を使い、初回と別名保存だけでパスを選ぶ
        const auto current = SceneSystem::GetCurrentScenePath();
        const bool choosePath = saveAs || current.empty();
        const auto path = choosePath
            ? SelectAssetFile(WinFileSystem::DialogMode::SaveFile, m_fileMenuDatabase->SourcePath("."), SCENE_EXTENSIONS)
            : std::string{};
        if (choosePath && path.empty())
            return false;

        // Pause中は実行結果の保存でStopの復元元を上書きしない
        const auto* target = choosePath ? m_fileMenuDatabase->FindByPath(path) : nullptr;
        if (m_state == EditorState::Pause && target && target->m_guid == *m_playSourceSceneGuid)
        {
            Logger::Warning("Choose a different file to save the paused Scene: " + path);
            return false;
        }

        const bool updatesCurrent = !saveAs || (target && m_fileMenuDatabase->FindByPath(current) == target);
        if (!SceneSystem::SaveScene(path) || !SceneSystem::SerializeScene())
        {
            SetActionMessage("Scene save failed. See Engine log.");
            return false;
        }
        if (updatesCurrent)
            m_sceneDirty = false;
        return true;
    }

    bool Editor::SaveAsset()
    {
        // 成功した書き出しだけを外し、残りの Asset も続けて保存する
        std::erase_if(m_unsavedAssets, [](const AssetGuid& guid) { return AssetSystem::Save(guid).has_value(); });
        if (!m_unsavedAssets.empty())
        {
            SetActionMessage("Asset save failed. See Engine log.");
            return false;
        }
        return true;
    }

    bool Editor::ProcessSaveRequest()
    {
        const auto request = std::exchange(m_saveRequest, std::nullopt);
        if (!request)
            return true;
        if (!SaveScene(*request == SaveMode::As) || !SaveAsset())
            return false;
        SetActionMessage({});
        return true;
    }

    void Editor::OpenScene(std::string_view path)
    {
        if (CanEditScene())
            m_sceneToOpen = path;
    }

    void Editor::OpenMaterial(AssetGuid guid)
    {
        m_materialEditor.RequestOpen(guid);
    }

    bool Editor::ProcessFileActions(const ApplicationAPI& application)
    {
        // 終了を優先し、拒否や書き込み失敗では同フレームの遷移も見送る
        const auto open = std::exchange(m_sceneToOpen, {});
        const bool close = std::exchange(m_closeRequested, false);
        if (!ProcessSaveRequest())
            return false;
        if (close)
        {
            if (m_sceneDirty || !m_unsavedAssets.empty())
            {
                const auto answer = ConfirmUnsavedChanges(m_window, L"Unsaved Changes",
                    L"Save changes before closing the Editor?");
                if (answer == IDCANCEL)
                    return false;
                if (answer == IDYES)
                {
                    Save();
                    if (!m_saveRequest || !ProcessSaveRequest())
                        return false;
                }
            }
            application.RequestQuit();
            return false;
        }
        if (open.empty() || !CanEditScene())
            return true;

        if (m_sceneDirty)
        {
            const auto answer = ConfirmUnsavedChanges(m_window, L"Unsaved Scene",
                L"Save changes to the current Scene before opening another?");
            if (answer == IDCANCEL || (answer == IDYES && !SaveScene()))
                return false;
        }
        return SceneSystem::LoadScene(open);
    }

    void Editor::InitializeProcessInspectors(std::span<const EditorProcess> processes)
    {
        // ECS が発行した Handle を使い、定義がある Process の Layout を一度構築する
        for (const auto& process : processes)
        {
            if (process.m_buildInspector)
                m_processInspectors.try_emplace(process.m_handle.m_index,
                    ProcessInspector{ std::string{ process.m_name }, process.m_buildInspector(InspectorBuilder{ *this }) });
        }
    }

    ProcessInspector* Editor::FindProcessInspector(ProcessHandle process) noexcept
    {
        const auto entry = m_processInspectors.find(process.m_index);
        return entry == m_processInspectors.end() ? nullptr : &entry->second;
    }

    void Editor::ClearProcessInspectors() noexcept
    {
        m_processInspectors.clear();
    }

    void Editor::Finalize()
    {
        if (m_window)
            DragAcceptFiles(std::exchange(m_window, nullptr), FALSE);
        ResetWorld();
        m_hierarchyClipboard.clear();
        m_activeWindow = nullptr;
        m_semiSelectedWindow = nullptr;
        m_assetBrowser = {};
        m_materialEditor = {};
        m_unsavedAssets.clear();
        m_saveRequest.reset();
        m_sceneToOpen.clear();
        m_closeRequested = false;
        m_hierarchy = {};
        m_inspector = {};
        m_profilerWindow = {};
        m_defaultDockPlaced = false;
        if (!m_imgui)
            return;

        // Queue の完了後、DX12 バックエンドの終了処理で外部ウィンドウも解放する
        const auto& io = ImGui::GetIO();
        if (io.BackendRendererUserData)
            ImGui_ImplDX12_Shutdown();

        auto& platformIO = ImGui::GetPlatformIO();
        if (m_origCreateWindow)
            platformIO.Renderer_CreateWindow = m_origCreateWindow;
        if (m_origSetWindowSize)
            platformIO.Renderer_SetWindowSize = m_origSetWindowSize;
        if (m_origDestroyWindow)
            platformIO.Renderer_DestroyWindow = m_origDestroyWindow;
        m_origCreateWindow = nullptr;
        m_origSetWindowSize = nullptr;
        m_origDestroyWindow = nullptr;
        m_origRenderWindow = nullptr;
        m_origSwapBuffers = nullptr;
        if (s_activeEditor == this)
            s_activeEditor = nullptr;

        m_snapshots.reset();
        m_activeSlotIndex = 0;
        if (m_assetBrowserIcons.RefCount != 0)
        {
            ImGui::UnregisterUserTexture(&m_assetBrowserIcons);
            m_assetBrowserIcons.DestroyPixels();
        }
        if (io.BackendPlatformUserData)
            ImGui_ImplWin32_Shutdown();
        ImPlot::DestroyContext(m_implot);
        ImGui::DestroyContext(m_imgui);
        m_implot = nullptr;
        m_imgui = nullptr;

        // フォントなどの Descriptor がすべて返却されてからヒープを解放する
        m_srvHeap.Reset();
        m_srvUsed.fill(false);
        m_graphics = nullptr;
        m_lastGameResource = nullptr;
        m_lastSceneResource = nullptr;
        m_gameSrv = {};
        m_sceneSrv = {};
        m_gameWindow = {};
        m_sceneWindow = {};
    }

    WindowMessageResult Editor::ProcessMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
    {
        if (message == WM_CLOSE && window == m_window)
        {
            m_closeRequested = true;
            return { true, 0 };
        }
        if (message == WM_DROPFILES && window == m_window)
        {
            // プラットフォームウィンドウへは登録せず、メイン HWND のクライアント座標だけを受け取る
            auto drop = reinterpret_cast<HDROP>(wParam);
            POINT point{};
            if (m_fileMenuDatabase && CanEditScene() && DragQueryPoint(drop, &point) && ClientToScreen(window, &point))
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
                        std::move(paths), *m_fileMenuDatabase, m_commands);
            }
            DragFinish(drop);
            return { true, 0 };
        }

        const auto result = m_imgui ? ImGui_ImplWin32_WndProcHandler(window, message, wParam, lParam) : 0;
        return { result != 0, result };
    }

    void Editor::UpdateViewSrv(ID3D12Device* device, std::size_t slot, ID3D12Resource* resource,
        ID3D12Resource*& lastResource)
    {
        if (resource && resource == lastResource)
            return;

        // 初回は Null SRV を作成し、以後はリソースポインタが変わったときだけ張り替える
        auto cpu = m_srvHeap->GetCPUDescriptorHandleForHeapStart();
        cpu.ptr += static_cast<SIZE_T>(slot) * m_srvStride;

        D3D12_SHADER_RESOURCE_VIEW_DESC view{};
        view.Format = resource ? resource->GetDesc().Format : DXGI_FORMAT_R8G8B8A8_UNORM;
        view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        view.Shader4ComponentMapping = D3D12_ENCODE_SHADER_4_COMPONENT_MAPPING(
            D3D12_SHADER_COMPONENT_MAPPING_FROM_MEMORY_COMPONENT_0,
            D3D12_SHADER_COMPONENT_MAPPING_FROM_MEMORY_COMPONENT_1,
            D3D12_SHADER_COMPONENT_MAPPING_FROM_MEMORY_COMPONENT_2,
            D3D12_SHADER_COMPONENT_MAPPING_FORCE_VALUE_1);
        view.Texture2D.MipLevels = 1;
        device->CreateShaderResourceView(resource, &view, cpu);
        lastResource = resource;
    }

    void Editor::WrappedCreateWindow(ImGuiViewport* viewport)
    {
        if (s_activeEditor && s_activeEditor->m_graphics)
            s_activeEditor->m_graphics->Flush(true);
        if (s_activeEditor && s_activeEditor->m_origCreateWindow)
            s_activeEditor->m_origCreateWindow(viewport);
    }

    void Editor::WrappedSetWindowSize(ImGuiViewport* viewport, ImVec2 size)
    {
        if (s_activeEditor && s_activeEditor->m_graphics)
            s_activeEditor->m_graphics->Flush(true);
        if (s_activeEditor && s_activeEditor->m_origSetWindowSize)
            s_activeEditor->m_origSetWindowSize(viewport, size);
    }

    void Editor::WrappedDestroyWindow(ImGuiViewport* viewport)
    {
        if (s_activeEditor && s_activeEditor->m_graphics)
            s_activeEditor->m_graphics->Flush(true);
        if (s_activeEditor && s_activeEditor->m_origDestroyWindow)
            s_activeEditor->m_origDestroyWindow(viewport);
    }

    void Editor::PrepareFrame(GraphicsSystem& graphics, bool mainWindowVisible, std::uint64_t profileStepFrameId)
    {
        HE_PROFILE_BREAKDOWN(MainBreakdownCategory::EditorUI);

        // 表示中のビューに合わせてカメラと描画先のリサイズを Graphics へ提出する
        auto gameCamera = graphics.GetGameCamera();
        const auto screenSize = graphics.GetScreenSize();
        if (screenSize.x > 0.0f && screenSize.y > 0.0f)
        {
            gameCamera.m_frustum.m_aspect = screenSize.x / screenSize.y;
            gameCamera.m_projection = gameCamera.m_frustum.ToMatrix();
        }
        const auto clearMode = graphics.GetGameClearMode();
        if (IsGameDisplayed(mainWindowVisible))
        {
            CameraSubmission submission{ graphics.GetGameRenderTarget(), gameCamera, clearMode, true };
#if HESTIA_PROFILE_COUNTERS
            submission.m_name = graphics.GetGameCameraName();
#endif
            graphics.SubmitCamera(submission);
        }

        if (const auto* scene = GetSceneView(mainWindowVisible))
        {
            if (m_sceneTarget.Resize(static_cast<int>(scene->m_size.x), static_cast<int>(scene->m_size.y)))
            {
                auto sceneCamera = scene->m_camera;
                sceneCamera.m_shadowDistance = gameCamera.m_shadowDistance;
                sceneCamera.m_cascadeCount = gameCamera.m_cascadeCount;
                sceneCamera.m_cascadeEndFractions = gameCamera.m_cascadeEndFractions;
                CameraSubmission submission{ &m_sceneTarget, sceneCamera, clearMode, false };
#if HESTIA_PROFILE_COUNTERS
                submission.m_name = "Scene";
#endif
                graphics.SubmitCamera(submission);
            }
        }

        // 主画面と切り離し先の DrawData を構築する
        ImGui_ImplDX12_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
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
            m_gameWindow.Draw(m_gameSrv.ptr, graphics.GetGameRenderTarget());
        }
        ImGui::SetNextWindowDockID(gameDock, ImGuiCond_FirstUseEver);
        {
            HE_PROFILE_SCOPE("SceneWindow");
            m_sceneWindow.Draw(m_sceneSrv.ptr, &m_sceneTarget);
        }
        if (m_fileMenuDatabase)
        {
            if (browserDock)
                ImGui::SetNextWindowDockID(browserDock, ImGuiCond_FirstUseEver);
            {
                HE_PROFILE_SCOPE("AssetBrowser");
                m_assetBrowser.Draw(*this, *m_fileMenuDatabase, m_commands, CanEditScene(), m_assetBrowserIcons.GetTexRef());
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
        if (m_fileMenuDatabase)
            {
                HE_PROFILE_SCOPE("MaterialEditor");
                m_materialEditor.Draw(*m_fileMenuDatabase, m_commands, CanEditScene());
            }
        {
            HE_PROFILE_SCOPE("SettingsWindow");
            m_settingsWindow.Draw(*this, m_commands, CanEditScene());
        }
        UpdateWindowFocus();
        CheckShortcutKey();
        {
            HE_PROFILE_SCOPE("ImGui::Render");
            ImGui::Render();
        }

        // メッセージ配送とゲームの更新に、今フレームの入力所有を引き継ぐ
        const auto& io = ImGui::GetIO();
        const bool sceneInput = m_sceneWindow.HasCameraInput();
        InputSystem::SetEditorCapture(io.WantCaptureMouse || sceneInput, io.WantCaptureKeyboard || sceneInput);

        // 切り離し済みプラットフォームウィンドウの位置・寸法・DrawData を確定する
        {
            HE_PROFILE_SCOPE("UpdatePlatformWindows");
            ImGui::UpdatePlatformWindows();
        }

        // 動的テクスチャ更新がある場合のみ先に Flush してメインスレッドで Upload を完了する
        auto& platformIO = ImGui::GetPlatformIO();
        bool hasPendingTexture = false;
        for (ImTextureData* texture : platformIO.Textures)
        {
            if (texture && texture->Status != ImTextureStatus_OK)
            {
                hasPendingTexture = true;
                break;
            }
        }
        if (hasPendingTexture)
        {
            graphics.Flush(true);
            for (ImTextureData* texture : platformIO.Textures)
            {
                if (texture && texture->Status != ImTextureStatus_OK)
                    ImGui_ImplDX12_UpdateTexture(texture);
            }
        }

        if (!m_snapshots)
            return;

        // 今回の書き込み枠へ全ビューポートの DrawData をディープコピーする
        HE_PROFILE_SCOPE("Snapshot Copy");
        auto& snapshot = m_snapshots->m_frames[graphics.GetWriteSlotIndex()];
        ImGuiViewport* mainViewport = ImGui::GetMainViewport();
        ImDrawData* mainDrawData = ImGui::GetDrawData();
        snapshot.m_hasMain = mainWindowVisible && mainDrawData && mainDrawData->Valid &&
            mainViewport && mainViewport->RendererUserData;
        if (snapshot.m_hasMain)
        {
            snapshot.m_mainRendererUserData = mainViewport->RendererUserData;
            snapshot.m_mainDrawData.CopyFrom(mainDrawData);
        }
        else
        {
            snapshot.m_mainRendererUserData = nullptr;
            snapshot.m_mainDrawData.Clear();
        }

        snapshot.m_subViewports.clear();
        for (int index = 1; index < platformIO.Viewports.Size; ++index)
        {
            ImGuiViewport* viewport = platformIO.Viewports[index];
            if (!viewport || (viewport->Flags & ImGuiViewportFlags_IsMinimized) ||
                !viewport->DrawData || !viewport->DrawData->Valid || !viewport->RendererUserData)
                continue;

            auto& sub = snapshot.m_subViewports.emplace_back();
            sub.m_flags = viewport->Flags;
            sub.m_rendererUserData = viewport->RendererUserData;
            sub.m_drawData.CopyFrom(viewport->DrawData);
        }
    }

    void Editor::RecordOverlay(const OverlayContext& context)
    {
        if (!context.m_device || !m_graphics || !m_snapshots)
            return;

        m_activeSlotIndex = context.m_slotIndex;

        // リサイズ等で RenderTarget のリソースが変わったときだけ予約 SRV スロットを張り替える
        if (auto* gameColor = context.GetColor(m_graphics->GetGameRenderTarget()))
            UpdateViewSrv(context.m_device, 0, gameColor, m_lastGameResource);
        if (auto* sceneColor = context.GetColor(&m_sceneTarget))
            UpdateViewSrv(context.m_device, 1, sceneColor, m_lastSceneResource);

        auto& snapshot = m_snapshots->m_frames[m_activeSlotIndex];
        if (!context.m_commandList || !snapshot.m_hasMain)
            return;

        ImGuiViewport proxy{};
        proxy.RendererUserData = snapshot.m_mainRendererUserData;
        snapshot.m_mainDrawData.m_drawData.OwnerViewport = &proxy;

        // 3D Draw がなかったフレームも Bindless Root Signature を外してから ImGui のヒープへ切り替える
        context.m_commandList->SetGraphicsRootSignature(nullptr);
        ID3D12DescriptorHeap* heaps[] = { m_srvHeap.Get() };
        context.m_commandList->SetDescriptorHeaps(1, heaps);
        ImGui_ImplDX12_RenderDrawData(&snapshot.m_mainDrawData.m_drawData, context.m_commandList);
        snapshot.m_mainDrawData.m_drawData.OwnerViewport = nullptr;
    }

    void Editor::PostExecuteOverlay()
    {
        if (!m_snapshots)
            return;

        auto& snapshot = m_snapshots->m_frames[m_activeSlotIndex];
        for (auto& sub : snapshot.m_subViewports)
        {
            ImGuiViewport proxy{};
            proxy.Flags = sub.m_flags;
            proxy.RendererUserData = sub.m_rendererUserData;
            sub.m_drawData.m_drawData.OwnerViewport = &proxy;
            proxy.DrawData = &sub.m_drawData.m_drawData;

            if (m_origRenderWindow)
                m_origRenderWindow(&proxy, nullptr);
            if (m_origSwapBuffers)
                m_origSwapBuffers(&proxy, nullptr);
            sub.m_drawData.m_drawData.OwnerViewport = nullptr;
        }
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
            if (ImGui::Button("Settings"))
                m_settingsWindow.Toggle();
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
        return request && IsViewportDisplayed(request->m_viewportId, presentMain) ? &*request : nullptr;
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
            auto message = L"Move this item to the Recycle Bin?\n\n" + PathFromUtf8(request->m_path).wstring();
            if (request->m_folder)
                message += L"\n\nAll files and folders inside will also be moved.";
            if (MessageBoxW(m_window, message.c_str(), L"Delete Asset", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES)
                m_commands.Enqueue(std::move(request->m_command), "Delete Asset");
        }
        const auto revision = m_fileMenuDatabase ? m_fileMenuDatabase->GetRevision() : 0;
        m_commands.ApplyPending([this](AssetGuid guid)
        {
            if (guid)
                MarkAssetDirty(guid);
            else if (CanEditScene())
                MarkSceneDirty();
        });

        // 削除コマンドが登録を外した項目は、編集済み Asset の集合からも外す
        if (m_fileMenuDatabase && m_fileMenuDatabase->GetRevision() != revision)
        {
            std::erase_if(m_unsavedAssets, [this](const AssetGuid& guid)
            {
                return m_fileMenuDatabase->FindByGuid(guid) == nullptr;
            });
        }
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
        m_sceneDirty = false;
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
        if (m_activeWindow != &m_assetBrowser || !m_fileMenuDatabase)
            return;
        if (ImGui::IsKeyPressed(ImGuiKey_F2, false))
            m_assetBrowser.RenameSelection();
        if (ImGui::IsKeyPressed(ImGuiKey_Delete, false))
            m_assetBrowser.DeleteSelection(*m_fileMenuDatabase);
    }

    void Editor::UpdateWindowFocus()
    {
        // Asset タイルの押下からドロップ確定までは、Inspector の Entity 選択を維持する
        const auto* payload = ImGui::GetDragDropPayload();
        if (m_assetBrowser.IsHoldingAssetTile() || (payload && payload->IsDataType(ASSET_PAYLOAD)))
            return;

        // 同じパネルの子領域へ移った場合は、対象と準選択をそのまま使う
        EditorWindow* windows[] = { &m_gameWindow, &m_sceneWindow, &m_hierarchy, &m_inspector, &m_assetBrowser, &m_profilerWindow,
            &m_materialEditor, &m_settingsWindow };
        const auto found = std::ranges::find_if(windows, &EditorWindow::HasFocus);
        auto* next = found != std::end(windows) ? *found : nullptr;
        if (next == m_activeWindow)
            return;

        // 遷移元と先から、表示状態と選択解除の方針をまとめて得る
        const auto rule = std::ranges::find_if(WINDOW_TRANSITIONS, [&](const auto& entry)
        {
            return (!entry.m_from || (m_activeWindow && entry.m_from == m_activeWindow->m_kind)) &&
                (!entry.m_to || (next && entry.m_to == next->m_kind));
        });

        // Inspector から準選択中のパネルに戻るときは、その対象を保ったまま Select に戻す
        auto* previousSemi = std::exchange(m_semiSelectedWindow, nullptr);
        if (previousSemi && previousSemi != next)
            previousSemi->SetState(EditorWindowState::None);
        if (m_activeWindow)
        {
            m_activeWindow->SetState(rule->m_sourceState);
            if (rule->m_sourceState == EditorWindowState::SemiSelect)
                m_semiSelectedWindow = m_activeWindow;
        }
        if (rule->m_clearHierarchySelection)
            m_hierarchy.ResetSelection();
        if (next)
            next->SetState(EditorWindowState::Select);
        m_activeWindow = next;
    }

    void Editor::AllocateSrv(ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE* cpu,
        D3D12_GPU_DESCRIPTOR_HANDLE* gpu)
    {
        auto& editor = *static_cast<Editor*>(info->UserData);
        const auto slot = std::ranges::find(editor.m_srvUsed, false);
        if (slot == editor.m_srvUsed.end())
        {
            Logger::Error("Editor SRV heap is full");
            std::terminate();
        }

        // CPU と GPU に同じスロットを返し、バックエンドが返却するまで再利用しない
        *slot = true;
        const auto offset = static_cast<SIZE_T>(slot - editor.m_srvUsed.begin()) * editor.m_srvStride;
        cpu->ptr = editor.m_srvHeap->GetCPUDescriptorHandleForHeapStart().ptr + offset;
        gpu->ptr = editor.m_srvHeap->GetGPUDescriptorHandleForHeapStart().ptr + offset;
    }

    void Editor::FreeSrv(ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE cpu,
        D3D12_GPU_DESCRIPTOR_HANDLE /*gpu*/)
    {
        auto& editor = *static_cast<Editor*>(info->UserData);
        const auto base = editor.m_srvHeap->GetCPUDescriptorHandleForHeapStart().ptr;
        editor.m_srvUsed[(cpu.ptr - base) / editor.m_srvStride] = false;
    }
}
