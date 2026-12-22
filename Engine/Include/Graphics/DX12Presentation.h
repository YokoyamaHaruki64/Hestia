/*=============================================================================

 File   : DX12Presentation.h
 Desc   : SwapChain、描画先、Depth、Present を管理する。

------------------------------------------------------------------------------

 Date   : 2026/11/07
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _DX12_PRESENTATION_H_
#define _DX12_PRESENTATION_H_

#include "Graphics/DX12Types.h"
#include "Profiler/ProfilerTypes.h"
#include <dxgi1_6.h>
#include <memory>
#include <span>
#include <unordered_map>
#include <vector>

namespace Hestia
{
    class DX12Descriptors;
    class RenderTarget;

    /// @brief 描画先および ShadowMap の GPU 資源と遷移状態を統合管理する
    struct DXRenderTarget
    {
        ComPtr<ID3D12Resource> color;                   // ShadowMap では null
        ComPtr<ID3D12Resource> depth;
        int rtv = -1;                                   // DX12Descriptors の RTV 位置。-1 は未作成
        std::vector<int> dsvs;                          // 描画先は 1 件、ShadowMap はスライスごとに 4 件
        uint32_t depthSrvIndex = UINT32_MAX;            // ShadowMap の全スライスを読む SRV。UINT32_MAX は未作成
        D3D12_VIEWPORT viewport{};                      // 資源の寸法と一致させ、寸法比較にも使う
        D3D12_RECT scissor{};
        D3D12_RESOURCE_STATES colorState = D3D12_RESOURCE_STATE_RENDER_TARGET; // 記録済みバリア後の状態。不要な遷移を省く
        D3D12_RESOURCE_STATES depthState = D3D12_RESOURCE_STATE_DEPTH_WRITE;

        void TransitionColor(ID3D12GraphicsCommandList* cmd, D3D12_RESOURCE_STATES state);
        void TransitionDepth(ID3D12GraphicsCommandList* cmd, D3D12_RESOURCE_STATES state);
    };

    /// @brief 各ビューの描画先と SwapChain の BackBuffer を管理する
    class DX12Presentation
    {
    public:
        void CreateSwapChain(IDXGIFactory7* dxgiFactory, ID3D12CommandQueue* queue, HWND hWnd, int width, int height);
        void CreateBackBufferViews(ID3D12Device* device, DX12Descriptors& descriptors);

        /// @brief 指定キーの描画先が目標寸法と一致して利用可能か確認する
        bool HasTargetWithSize(const RenderTarget* key, int width, int height) const;

        /// @brief 指定したキーの描画資源と範囲を指定寸法に揃える
        /// @pre 既存資源を置き換える場合は Direct Queue が旧資源を使い終わっていること
        /// @return 描画先。キーが null か寸法が 0 以下なら nullptr
        DXRenderTarget* EnsureColorTarget(ID3D12Device* device, DX12Descriptors& descriptors,
            const RenderTarget* key, int width, int height);

        /// @brief 指定ビュー用の影用深度配列（4スライス）と DSV・SRV を用意する
        DXRenderTarget* EnsureShadowMap(ID3D12Device* device, DX12Descriptors& descriptors,
            const RenderTarget* ownerKey);

        DXRenderTarget* FindTarget(const RenderTarget* key);
        const DXRenderTarget* FindTarget(const RenderTarget* key) const;

        /// @brief BackBuffer をクライアント領域に合わせて再作成する
        /// @pre Direct Queue が既存の描画資源を使い終わっていること
        void ResizeBackBuffers(ID3D12Device* device, DX12Descriptors& descriptors, int width, int height);

        /// @brief パス間のリストで、描画先を書き込み用へ遷移して Color と Depth をクリアする
        /// @note 状態を追跡するため、レンダースレッドだけが呼ぶ。描画先の設定は各パスのリストが行う
        void PrepareTarget(ID3D12GraphicsCommandList* cmd, const DX12Descriptors& descriptors, DXRenderTarget& target);
        void TransitionTargetsForOverlay(ID3D12GraphicsCommandList* cmd, std::span<DXRenderTarget* const> drawnTargets);
        D3D12_CPU_DESCRIPTOR_HANDLE PrepareBackBufferForOverlay(ID3D12GraphicsCommandList* cmd,
            const DX12Descriptors& descriptors, bool clearBackBuffer);
        void RecordBackBufferCopy(ID3D12GraphicsCommandList* commandList, const DX12Descriptors& descriptors,
            DXRenderTarget& source, bool keepAsRenderTarget);
        void EndOverlayDraw(ID3D12GraphicsCommandList* cmd);
        D3D12_CPU_DESCRIPTOR_HANDLE GetCurrentBackBufferRtv(const DX12Descriptors& descriptors) const;

        /// @brief メイン SwapChain を Present する。失敗は Fatal
        void Present();
        void Finalize();

#if HESTIA_PROFILER_ENABLED
        /// @brief 管理中のColor TargetとShadow Mapの件数を設定する
        void GatherMemoryStats(MemoryStats& stats) const
        {
            stats.renderTargetCount = m_targets.size();
            stats.shadowMapCount = m_shadowMaps.size();
        }
#endif

    private:
        // SwapChain から全 BackBuffer の参照を取得し直す
        void GetBackBuffers();
        // 現在の BackBuffer を指定した状態間で遷移する
        void TransitionBackBuffer(ID3D12GraphicsCommandList* cmd, D3D12_RESOURCE_STATES before,
            D3D12_RESOURCE_STATES after) const;

        static constexpr int MAX_BACKBUFFER_COUNT = 3;
        static constexpr float CLEAR_COLOR[4] = { 0.1f, 0.4f, 0.5f, 1.0f }; // 描画先の作成時の最適クリア値と一致させる
        ComPtr<IDXGISwapChain4> m_swapChain;
        ComPtr<ID3D12Resource> m_backBuffers[MAX_BACKBUFFER_COUNT];
        int m_backBufferRtvIndices[MAX_BACKBUFFER_COUNT] = { -1, -1, -1 }; // リサイズ後も同じ RTV 位置へ作り直す
        bool m_allowTearing = false;                    // CreateSwapChain で判定し、ResizeBuffers と Present のフラグにも使う
        std::unordered_map<const RenderTarget*, std::unique_ptr<DXRenderTarget>> m_targets;    // キーはメインスレッド所有の RenderTarget。作成時に不変のフォーマットだけを読む
        std::unordered_map<const RenderTarget*, std::unique_ptr<DXRenderTarget>> m_shadowMaps; // 描画先ごとの影用深度配列
    };
}

#endif // _DX12_PRESENTATION_H_
