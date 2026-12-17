/*=============================================================================

 File   : DX12Presentation.h
 Desc   : SwapChain、描画先、Depth、Present を管理する。

------------------------------------------------------------------------------

 Date   : 2026/11/07
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _DX12_PRESENTATION_H_
#define _DX12_PRESENTATION_H_

#include "Graphics/DX12Object.h"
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
        ComPtr<ID3D12Resource> m_color;
        ComPtr<ID3D12Resource> m_depth;
        int m_rtv = -1;
        std::vector<int> m_dsvs;
        uint32_t m_depthSrvIndex = UINT32_MAX;
        D3D12_VIEWPORT m_viewport{};
        D3D12_RECT m_scissor{};
        D3D12_RESOURCE_STATES m_colorState = D3D12_RESOURCE_STATE_RENDER_TARGET;
        D3D12_RESOURCE_STATES m_depthState = D3D12_RESOURCE_STATE_DEPTH_WRITE;

        void TransitionColor(ID3D12GraphicsCommandList* cmd, D3D12_RESOURCE_STATES state);
        void TransitionDepth(ID3D12GraphicsCommandList* cmd, D3D12_RESOURCE_STATES state);
    };

    /// @brief 各ビューの描画先と SwapChain の BackBuffer を管理する
    class DX12Presentation
    {
    public:
        bool CreateSwapChain(IDXGIFactory7* dxgiFactory, ID3D12CommandQueue* queue, HWND hWnd, int width, int height);
        bool CreateBackBufferViews(ID3D12Device* device, DX12Descriptors& descriptors);

        /// @brief 指定キーの描画先が目標寸法と一致して利用可能か確認する
        bool HasTargetWithSize(const RenderTarget* key, int width, int height) const;

        /// @brief 指定したキーの描画資源と範囲を指定寸法に揃える
        /// @pre 既存資源を置き換える場合は Direct Queue が旧資源を使い終わっていること
        DXRenderTarget* EnsureColorTarget(ID3D12Device* device, DX12Descriptors& descriptors,
            const RenderTarget* key, int width, int height);

        /// @brief 指定ビュー用の影用深度配列（4スライス）と DSV・SRV を用意する
        DXRenderTarget* EnsureShadowMap(ID3D12Device* device, DX12Descriptors& descriptors,
            const RenderTarget* ownerKey);

        DXRenderTarget* FindTarget(const RenderTarget* key);
        const DXRenderTarget* FindTarget(const RenderTarget* key) const;

        /// @brief BackBuffer をクライアント領域に合わせて再作成する
        /// @pre Direct Queue が既存の描画資源を使い終わっていること
        bool ResizeBackBuffers(ID3D12Device* device, DX12Descriptors& descriptors, int width, int height);

        void BeginDraw(ID3D12GraphicsCommandList* cmd, const DX12Descriptors& descriptors, DXRenderTarget& target);
        void TransitionTargetsForOverlay(ID3D12GraphicsCommandList* cmd, std::span<DXRenderTarget* const> drawnTargets);
        D3D12_CPU_DESCRIPTOR_HANDLE PrepareBackBufferForOverlay(ID3D12GraphicsCommandList* cmd,
            const DX12Descriptors& descriptors, bool clearBackBuffer);
        void RecordBackBufferCopy(ID3D12GraphicsCommandList* commandList, const DX12Descriptors& descriptors,
            DXRenderTarget& source, bool keepAsRenderTarget);
        void EndOverlayDraw(ID3D12GraphicsCommandList* cmd);
        D3D12_CPU_DESCRIPTOR_HANDLE GetCurrentBackBufferRtv(const DX12Descriptors& descriptors) const;

        /// @brief メイン SwapChain を Present し、DXGI が成功を返した場合に true を返す
        bool Present();
        void Finalize();

#if HESTIA_PROFILER_ENABLED
        /// @brief 管理中のColor TargetとShadow Mapの件数を設定する
        void GatherMemoryStats(MemoryStats& stats) const
        {
            stats.m_renderTargetCount = m_targets.size();
            stats.m_shadowMapCount = m_shadowMaps.size();
        }
#endif

    private:
        bool GetBackBuffers();

        static constexpr int MAX_BACKBUFFER_COUNT = 3;
        static constexpr float CLEAR_COLOR[4] = { 0.1f, 0.4f, 0.5f, 1.0f };
        ComPtr<IDXGISwapChain4> m_SwapChain;
        ComPtr<ID3D12Resource> m_BackBuffers[MAX_BACKBUFFER_COUNT];
        int m_backBufferRtvIndices[MAX_BACKBUFFER_COUNT] = { -1, -1, -1 };
        bool m_AllowTearing = false;
        std::unordered_map<const RenderTarget*, std::unique_ptr<DXRenderTarget>> m_targets;
        std::unordered_map<const RenderTarget*, std::unique_ptr<DXRenderTarget>> m_shadowMaps;
    };
}

#endif // _DX12_PRESENTATION_H_
