/*=============================================================================

 File   : EditorImGuiBackend.h
 Desc   : Editor の ImGui を Win32／DX12 へ接続し、描画データをレンダースレッドへ渡す。

------------------------------------------------------------------------------

 Date   : 2026/12/20
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _EDITOR_IMGUI_BACKEND_H_
#define _EDITOR_IMGUI_BACKEND_H_

#include <array>
#include <cstddef>
#include <filesystem>
#include <memory>

#include "Utility/Include/WindowsHeaders.h"
#include <d3d12.h>
#include <wrl/client.h>

#include "imgui.h"

struct ImGui_ImplDX12_InitInfo;

namespace Hestia
{
    class GraphicsSystem;
    class RenderTarget;
    struct ImGuiSnapshotStorage;
    struct OverlayContext;

    /// @brief ImGui と Win32・DX12 バックエンドの寿命、UI 用 SRV ヒープ、マルチビューポートの描画の中継を持つ
    /// @note 構築で初期化し、破棄で決まった順に終了する。初期化の失敗は Fatal で終了する
    class EditorImGuiBackend
    {
    public:
        /// @brief ImGui のコンテキストとバックエンドを作り、Graphics へ描画を登録する
        /// @param graphics 本 Backend より長く生存する Graphics。描画の待機とゲーム描画先の参照に使う
        /// @param sceneTarget Editor が所有する Scene の描画先。本 Backend より長く生存する
        EditorImGuiBackend(HWND window, ID3D12Device* device, ID3D12CommandQueue* queue, DXGI_FORMAT format,
            int framesInFlight, GraphicsSystem& graphics, const RenderTarget& sceneTarget);
        /// @brief DX12 バックエンド → 描画関数の復元 → Win32 → コンテキスト → SRV ヒープの順に終了する
        /// @pre レンダースレッドが止まり、描画のフックが外れている
        ~EditorImGuiBackend();

        EditorImGuiBackend(const EditorImGuiBackend&) = delete;
        EditorImGuiBackend& operator=(const EditorImGuiBackend&) = delete;

        /// @brief SDK のアイコンアトラスを読み込み、ImGui に登録する。読み込めない場合は Fatal で終了する
        void LoadAssetBrowserIcons(const std::filesystem::path& path);
        ImTextureRef GetAssetBrowserIcons() { return m_assetBrowserIcons.GetTexRef(); }

        /// @brief Game と Scene の描画結果を ImGui の画像として表示する SRV
        D3D12_GPU_DESCRIPTOR_HANDLE GetGameSrv() const noexcept { return m_gameSrv; }
        D3D12_GPU_DESCRIPTOR_HANDLE GetSceneSrv() const noexcept { return m_sceneSrv; }

        /// @brief ImGui の新しいフレームを始める
        void BeginFrame();
        /// @brief 今フレームの UI の構築を終えて描画データを作る
        void Render();
        /// @brief 切り離したウィンドウを更新し、今回の書き込み枠へ全ビューポートの描画データを写す
        void FinishFrame(bool mainWindowVisible);

        /// @brief Win32 のメッセージを ImGui へ渡す。ImGui が使った場合は 0 以外
        LRESULT ProcessMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam);

        /// @brief レンダースレッドのメイン CommandList へ UI と SRV の更新を記録する
        void RecordOverlay(const OverlayContext& context);
        /// @brief 切り離し済みのマルチビューポートを描画する
        void PostExecuteOverlay();

    private:
        static void AllocateSrv(ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE* cpu,
            D3D12_GPU_DESCRIPTOR_HANDLE* gpu);
        static void FreeSrv(ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE cpu,
            D3D12_GPU_DESCRIPTOR_HANDLE gpu);
        // 描画先のリソースが変わったときだけ予約した SRV を張り替える。初回は Null SRV を作る
        void UpdateViewSrv(ID3D12Device* device, std::size_t slot, ID3D12Resource* resource,
            Microsoft::WRL::ComPtr<ID3D12Resource>& lastResource);
        // マルチビューポートの作成・寸法変更・破棄は、レンダースレッドの描画を待ってから行う
        static void WrappedCreateWindow(ImGuiViewport* viewport);
        static void WrappedSetWindowSize(ImGuiViewport* viewport, ImVec2 size);
        static void WrappedDestroyWindow(ImGuiViewport* viewport);

        static constexpr unsigned int SRV_CAPACITY = 64;

        GraphicsSystem& m_graphics;
        const RenderTarget& m_sceneTarget;
        Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_srvHeap;
        std::array<bool, SRV_CAPACITY> m_srvUsed{};
        unsigned int m_srvStride = 0;
        Microsoft::WRL::ComPtr<ID3D12Resource> m_lastGameResource;
        Microsoft::WRL::ComPtr<ID3D12Resource> m_lastSceneResource;
        D3D12_GPU_DESCRIPTOR_HANDLE m_gameSrv{};
        D3D12_GPU_DESCRIPTOR_HANDLE m_sceneSrv{};
        std::unique_ptr<ImGuiSnapshotStorage> m_snapshots;  // レンダースレッドへ渡す枠ごとの描画データの写し
        std::size_t m_activeSlotIndex = 0;                  // レンダースレッドが記録中の枠
        void (*m_origCreateWindow)(ImGuiViewport*) = nullptr;
        void (*m_origSetWindowSize)(ImGuiViewport*, ImVec2) = nullptr;
        void (*m_origDestroyWindow)(ImGuiViewport*) = nullptr;
        void (*m_origRenderWindow)(ImGuiViewport*, void*) = nullptr;
        void (*m_origSwapBuffers)(ImGuiViewport*, void*) = nullptr;
        inline static EditorImGuiBackend* s_active = nullptr;  // 差し替えた描画関数が参照する稼働中の Backend
        ImGuiContext* m_imgui = nullptr;
        ImTextureData m_assetBrowserIcons;
    };
}

#endif // _EDITOR_IMGUI_BACKEND_H_
