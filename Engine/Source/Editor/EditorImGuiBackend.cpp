/*=============================================================================

 File   : EditorImGuiBackend.cpp
 Desc   : Editor の ImGui を Win32／DX12 へ接続し、描画データをレンダースレッドへ渡す。

------------------------------------------------------------------------------

 Date   : 2026/12/20
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Profiler/Profiler.h"
#include "Editor/EditorImGuiBackend.h"

#include <algorithm>
#include <cstring>
#include <vector>

#include "imgui_internal.h"
#include "backends/imgui_impl_dx12.h"
#include "backends/imgui_impl_win32.h"
#include "DirectXTex/DirectXTex.h"
#include "Editor/Panel/AssetBrowser.h"
#include "Graphics/GraphicsSystem.h"
#include "Graphics/OverlayHook.h"
#include "Graphics/RenderTarget.h"
#include "Log/Logger.h"
#include "Utility/Include/StringUtils.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(
    HWND window, UINT message, WPARAM wParam, LPARAM lParam);

namespace Hestia
{
    namespace
    {
        // Graphics が所有する描画のフックから、Backend の記録へ中継する
        class EditorOverlayHook final : public IOverlayHook
        {
        public:
            explicit EditorOverlayHook(EditorImGuiBackend& backend) : m_backend(backend) {}

            void RecordMain(const OverlayContext& context) override { m_backend.RecordOverlay(context); }
            void PostExecute() override { m_backend.PostExecuteOverlay(); }

        private:
            EditorImGuiBackend& m_backend;
        };
    }

    // レンダースレッドが描画するまで保持する、ImGui の描画データの写し
    struct ImGuiDrawDataCopy
    {
        ImDrawData drawData{};

        ImGuiDrawDataCopy() = default;
        ~ImGuiDrawDataCopy() { Clear(); }
        ImGuiDrawDataCopy(const ImGuiDrawDataCopy&) = delete;
        ImGuiDrawDataCopy& operator=(const ImGuiDrawDataCopy&) = delete;
        ImGuiDrawDataCopy(ImGuiDrawDataCopy&& other) noexcept : drawData(other.drawData)
        {
            other.drawData.CmdLists.Data = nullptr;
            other.drawData.CmdLists.Size = 0;
            other.drawData.CmdLists.Capacity = 0;
            other.drawData.Clear();
        }
        ImGuiDrawDataCopy& operator=(ImGuiDrawDataCopy&& other) noexcept
        {
            if (this != &other)
            {
                Clear();
                drawData = other.drawData;
                other.drawData.CmdLists.Data = nullptr;
                other.drawData.CmdLists.Size = 0;
                other.drawData.CmdLists.Capacity = 0;
                other.drawData.Clear();
            }
            return *this;
        }

        void Clear()
        {
            for (ImDrawList* list : drawData.CmdLists)
                IM_DELETE(list);
            drawData.CmdLists.clear();
            drawData.Clear();
        }

        void CopyFrom(const ImDrawData* source)
        {
            Clear();
            if (!source || !source->Valid)
                return;

            drawData.Valid = source->Valid;
            drawData.FrameCount = source->FrameCount;
            drawData.DisplayPos = source->DisplayPos;
            drawData.DisplaySize = source->DisplaySize;
            drawData.FramebufferScale = source->FramebufferScale;
            drawData.OwnerViewport = nullptr;
            drawData.Textures = nullptr;

            for (const ImDrawList* sourceList : source->CmdLists)
            {
                ImDrawList* copy = sourceList->CloneOutput();
                for (ImDrawCmd& cmd : copy->CmdBuffer)
                    cmd.TexRef = ImTextureRef(cmd.GetTexID());
                drawData.AddDrawList(copy);
            }
        }
    };

    struct ImGuiSubViewportSnapshot
    {
        ImGuiViewportFlags flags = 0;
        void* rendererUserData = nullptr;
        ImGuiDrawDataCopy drawData;
    };

    struct ImGuiFrameSnapshot
    {
        bool hasMain = false;
        void* mainRendererUserData = nullptr;
        ImGuiDrawDataCopy mainDrawData;
        std::vector<ImGuiSubViewportSnapshot> subViewports;
    };

    struct ImGuiSnapshotStorage
    {
        std::array<ImGuiFrameSnapshot, DX12_FRAME_COUNT> frames;
    };

    EditorImGuiBackend::EditorImGuiBackend(HWND window, ID3D12Device* device, ID3D12CommandQueue* queue,
        DXGI_FORMAT format, int framesInFlight, GraphicsSystem& graphics, const RenderTarget& sceneTarget)
        : m_graphics(graphics), m_sceneTarget(sceneTarget)
    {
        assert(device && queue && s_active == nullptr);

        // Scene 用 Descriptor から独立させ、切り離したウィンドウとも同じ UI 用ヒープを使う
        D3D12_DESCRIPTOR_HEAP_DESC heapDesc{};
        heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        heapDesc.NumDescriptors = SRV_CAPACITY;
        heapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        if (FAILED(device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(m_srvHeap.GetAddressOf()))))
            Logger::Fatal("Could not create the Editor SRV heap");
        m_srvStride = device->GetDescriptorHandleIncrementSize(heapDesc.Type);

        // ヒープの先頭は Game と Scene の各 SRV に予約し、固定ハンドル確定後に Null SRV で初期化する
        m_srvUsed[0] = true;
        m_srvUsed[1] = true;
        const auto gpuStart = m_srvHeap->GetGPUDescriptorHandleForHeapStart();
        m_gameSrv = gpuStart;
        m_sceneSrv = { gpuStart.ptr + m_srvStride };
        UpdateViewSrv(device, 0, nullptr, m_lastGameResource);
        UpdateViewSrv(device, 1, nullptr, m_lastSceneResource);

        // メインの HWND に Win32 バックエンドを結び、外部ウィンドウの管理も委ねる
        IMGUI_CHECKVERSION();
        m_imgui = ImGui::CreateContext();
        auto& io = ImGui::GetIO();
        io.ConfigFlags |= ImGuiConfigFlags_DockingEnable | ImGuiConfigFlags_ViewportsEnable;
        io.IniFilename = nullptr;
        if (!ImGui_ImplWin32_Init(window))
            Logger::Fatal("Could not initialize the ImGui Win32 backend");

        // 主画面と Viewport は、同じ Device と Direct Queue に描画を送る
        ImGui_ImplDX12_InitInfo info{};
        info.Device = device;
        info.CommandQueue = queue;
        info.NumFramesInFlight = framesInFlight;
        info.RTVFormat = format;
        info.DSVFormat = DXGI_FORMAT_UNKNOWN;
        info.UserData = this;
        info.SrvDescriptorHeap = m_srvHeap.Get();
        info.SrvDescriptorAllocFn = &EditorImGuiBackend::AllocateSrv;
        info.SrvDescriptorFreeFn = &EditorImGuiBackend::FreeSrv;
        if (!ImGui_ImplDX12_Init(&info))
            Logger::Fatal("Could not initialize the ImGui Direct3D 12 backend");

        // マルチビューポートの破棄・サイズ変更は描画待ち後に回し、描画関数自体は保存してレンダー側で呼ぶ
        auto& platformIO = ImGui::GetPlatformIO();
        m_origCreateWindow = platformIO.Renderer_CreateWindow;
        m_origSetWindowSize = platformIO.Renderer_SetWindowSize;
        m_origDestroyWindow = platformIO.Renderer_DestroyWindow;
        m_origRenderWindow = platformIO.Renderer_RenderWindow;
        m_origSwapBuffers = platformIO.Renderer_SwapBuffers;
        s_active = this;
        platformIO.Renderer_CreateWindow = &EditorImGuiBackend::WrappedCreateWindow;
        platformIO.Renderer_SetWindowSize = &EditorImGuiBackend::WrappedSetWindowSize;
        platformIO.Renderer_DestroyWindow = &EditorImGuiBackend::WrappedDestroyWindow;

        // レンダースレッドへ渡す描画データの枠を用意してから、描画のフックを登録する
        m_snapshots = std::make_unique<ImGuiSnapshotStorage>();
        m_graphics.AddOverlayHook(std::make_unique<EditorOverlayHook>(*this));
    }

    EditorImGuiBackend::~EditorImGuiBackend()
    {
        // Queue の完了後、DX12 バックエンドの終了処理で外部ウィンドウも解放する
        ImGui_ImplDX12_Shutdown();

        // 差し替えた描画関数を元に戻す
        auto& platformIO = ImGui::GetPlatformIO();
        platformIO.Renderer_CreateWindow = m_origCreateWindow;
        platformIO.Renderer_SetWindowSize = m_origSetWindowSize;
        platformIO.Renderer_DestroyWindow = m_origDestroyWindow;
        s_active = nullptr;

        // 描画データの写しと登録した画像を解放してから、Win32 バックエンドとコンテキストを終了する
        m_snapshots.reset();
        if (m_assetBrowserIcons.RefCount != 0)
        {
            ImGui::UnregisterUserTexture(&m_assetBrowserIcons);
            m_assetBrowserIcons.DestroyPixels();
        }
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext(m_imgui);

        // フォントなどの Descriptor がすべて返却されてからヒープを解放する
        m_lastGameResource.Reset();
        m_lastSceneResource.Reset();
        m_srvHeap.Reset();
    }

    void EditorImGuiBackend::LoadAssetBrowserIcons(const std::filesystem::path& path)
    {
        // SDK 側の PNG を起動時に読み込み、アトラスの差し替えを反映する
        DirectX::ScratchImage decoded;
        if (FAILED(DirectX::LoadFromWICFile(path.c_str(),
            DirectX::WIC_FLAGS_FORCE_RGB | DirectX::WIC_FLAGS_IGNORE_SRGB, nullptr, decoded)))
            Logger::Fatal("Could not decode Asset Browser icons: " + PathToUtf8(path));

        // RGBA の画素を ImGui に登録し、最初の描画時の転送と SRV 割り当てを既存バックエンドに任せる
        constexpr int width = AssetBrowser::ICON_CELL_SIZE * AssetBrowser::ICON_COLUMNS;
        constexpr int height = AssetBrowser::ICON_CELL_SIZE * AssetBrowser::ICON_ROWS;
        const auto* image = decoded.GetImage(0, 0, 0);
        if (!image || image->width != width || image->height != height ||
            image->format != DXGI_FORMAT_R8G8B8A8_UNORM)
            Logger::Fatal("Asset Browser icon atlas must match the RGBA8 icon grid: " + PathToUtf8(path));
        m_assetBrowserIcons.Create(ImTextureFormat_RGBA32, width, height);
        m_assetBrowserIcons.UseColors = true;
        const std::size_t pitch = m_assetBrowserIcons.GetPitch();
        for (int row = 0; row < height; ++row)
            std::memcpy(m_assetBrowserIcons.GetPixelsAt(0, row), image->pixels + row * image->rowPitch, pitch);
        ImGui::RegisterUserTexture(&m_assetBrowserIcons);
    }

    void EditorImGuiBackend::BeginFrame()
    {
        ImGui_ImplDX12_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
    }

    void EditorImGuiBackend::Render()
    {
        HE_PROFILE_SCOPE("ImGui::Render");
        ImGui::Render();
    }

    void EditorImGuiBackend::FinishFrame(bool mainWindowVisible)
    {
        // 切り離し済みプラットフォームウィンドウの位置・寸法・DrawData を確定する
        {
            HE_PROFILE_SCOPE("UpdatePlatformWindows");
            ImGui::UpdatePlatformWindows();
        }

        // 動的テクスチャ更新がある場合のみ先に Flush してメインスレッドで Upload を完了する
        auto& platformIO = ImGui::GetPlatformIO();
        const bool hasPendingTexture = std::ranges::any_of(platformIO.Textures,
            [](const ImTextureData* texture) { return texture && texture->Status != ImTextureStatus_OK; });
        if (hasPendingTexture)
        {
            m_graphics.Flush(true);
            for (ImTextureData* texture : platformIO.Textures)
            {
                if (texture && texture->Status != ImTextureStatus_OK)
                    ImGui_ImplDX12_UpdateTexture(texture);
            }
        }

        // 今回の書き込み枠へ全ビューポートの DrawData をディープコピーする
        HE_PROFILE_SCOPE("Snapshot Copy");
        auto& snapshot = m_snapshots->frames[m_graphics.GetWriteSlotIndex()];
        ImGuiViewport* mainViewport = ImGui::GetMainViewport();
        ImDrawData* mainDrawData = ImGui::GetDrawData();
        snapshot.hasMain = mainWindowVisible && mainDrawData && mainDrawData->Valid &&
            mainViewport && mainViewport->RendererUserData;
        if (snapshot.hasMain)
        {
            snapshot.mainRendererUserData = mainViewport->RendererUserData;
            snapshot.mainDrawData.CopyFrom(mainDrawData);
        }
        else
        {
            snapshot.mainRendererUserData = nullptr;
            snapshot.mainDrawData.Clear();
        }

        snapshot.subViewports.clear();
        for (int index = 1; index < platformIO.Viewports.Size; ++index)
        {
            ImGuiViewport* viewport = platformIO.Viewports[index];
            if (!viewport || (viewport->Flags & ImGuiViewportFlags_IsMinimized) ||
                !viewport->DrawData || !viewport->DrawData->Valid || !viewport->RendererUserData)
                continue;

            auto& sub = snapshot.subViewports.emplace_back();
            sub.flags = viewport->Flags;
            sub.rendererUserData = viewport->RendererUserData;
            sub.drawData.CopyFrom(viewport->DrawData);
        }
    }

    LRESULT EditorImGuiBackend::ProcessMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
    {
        return ImGui_ImplWin32_WndProcHandler(window, message, wParam, lParam);
    }

    void EditorImGuiBackend::RecordOverlay(const OverlayContext& context)
    {
        if (!context.device)
            return;

        m_activeSlotIndex = context.slotIndex;

        // リサイズ等で RenderTarget のリソースが変わったときだけ予約 SRV スロットを張り替える
        if (auto* gameColor = context.GetColor(m_graphics.GetGameRenderTarget()))
            UpdateViewSrv(context.device, 0, gameColor, m_lastGameResource);
        if (auto* sceneColor = context.GetColor(&m_sceneTarget))
            UpdateViewSrv(context.device, 1, sceneColor, m_lastSceneResource);

        auto& snapshot = m_snapshots->frames[m_activeSlotIndex];
        if (!context.commandList || !snapshot.hasMain)
            return;

        ImGuiViewport proxy{};
        proxy.RendererUserData = snapshot.mainRendererUserData;
        snapshot.mainDrawData.drawData.OwnerViewport = &proxy;

        // 3D Draw がなかったフレームも Bindless Root Signature を外してから ImGui のヒープへ切り替える
        context.commandList->SetGraphicsRootSignature(nullptr);
        ID3D12DescriptorHeap* heaps[] = { m_srvHeap.Get() };
        context.commandList->SetDescriptorHeaps(1, heaps);
        ImGui_ImplDX12_RenderDrawData(&snapshot.mainDrawData.drawData, context.commandList);
        snapshot.mainDrawData.drawData.OwnerViewport = nullptr;
    }

    void EditorImGuiBackend::PostExecuteOverlay()
    {
        auto& snapshot = m_snapshots->frames[m_activeSlotIndex];
        for (auto& sub : snapshot.subViewports)
        {
            ImGuiViewport proxy{};
            proxy.Flags = sub.flags;
            proxy.RendererUserData = sub.rendererUserData;
            sub.drawData.drawData.OwnerViewport = &proxy;
            proxy.DrawData = &sub.drawData.drawData;

            if (m_origRenderWindow)
                m_origRenderWindow(&proxy, nullptr);
            if (m_origSwapBuffers)
                m_origSwapBuffers(&proxy, nullptr);
            sub.drawData.drawData.OwnerViewport = nullptr;
        }
    }

    void EditorImGuiBackend::UpdateViewSrv(ID3D12Device* device, std::size_t slot, ID3D12Resource* resource,
        Microsoft::WRL::ComPtr<ID3D12Resource>& lastResource)
    {
        if (resource && resource == lastResource.Get())
            return;

        // 初回は Null SRV を作成し、以後はリソースポインタが変わったときだけ張り替える。
        // 参照を持ち続け、解放後に同じアドレスへ作られた別の資源を同じものと見誤らないようにする
        auto cpu = m_srvHeap->GetCPUDescriptorHandleForHeapStart();
        cpu.ptr += static_cast<SIZE_T>(slot) * m_srvStride;

        D3D12_SHADER_RESOURCE_VIEW_DESC view{};
        // FinalColor は型なしの資源。値は sRGB に変換済みなので、そのまま読む形式を選ぶ
        view.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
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

    void EditorImGuiBackend::WrappedCreateWindow(ImGuiViewport* viewport)
    {
        s_active->m_graphics.Flush(true);
        s_active->m_origCreateWindow(viewport);
    }

    void EditorImGuiBackend::WrappedSetWindowSize(ImGuiViewport* viewport, ImVec2 size)
    {
        s_active->m_graphics.Flush(true);
        s_active->m_origSetWindowSize(viewport, size);
    }

    void EditorImGuiBackend::WrappedDestroyWindow(ImGuiViewport* viewport)
    {
        s_active->m_graphics.Flush(true);
        s_active->m_origDestroyWindow(viewport);
    }

    void EditorImGuiBackend::AllocateSrv(ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE* cpu,
        D3D12_GPU_DESCRIPTOR_HANDLE* gpu)
    {
        auto& backend = *static_cast<EditorImGuiBackend*>(info->UserData);
        const auto slot = std::ranges::find(backend.m_srvUsed, false);
        if (slot == backend.m_srvUsed.end())
            Logger::Fatal("Editor SRV heap is full");

        // CPU と GPU に同じスロットを返し、バックエンドが返却するまで再利用しない
        *slot = true;
        const auto offset = static_cast<SIZE_T>(slot - backend.m_srvUsed.begin()) * backend.m_srvStride;
        cpu->ptr = backend.m_srvHeap->GetCPUDescriptorHandleForHeapStart().ptr + offset;
        gpu->ptr = backend.m_srvHeap->GetGPUDescriptorHandleForHeapStart().ptr + offset;
    }

    void EditorImGuiBackend::FreeSrv(ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE cpu,
        D3D12_GPU_DESCRIPTOR_HANDLE /*gpu*/)
    {
        auto& backend = *static_cast<EditorImGuiBackend*>(info->UserData);
        const auto base = backend.m_srvHeap->GetCPUDescriptorHandleForHeapStart().ptr;
        backend.m_srvUsed[(cpu.ptr - base) / backend.m_srvStride] = false;
    }
}
