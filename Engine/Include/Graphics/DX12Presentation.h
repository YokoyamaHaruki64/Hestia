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
#include "Graphics/ViewTextures.h"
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

    /// @brief 各ビューの描画先と SwapChain の BackBuffer を管理する
    class DX12Presentation
    {
    public:
        void CreateSwapChain(IDXGIFactory7* dxgiFactory, ID3D12CommandQueue* queue, HWND hWnd, int width, int height);
        void CreateBackBufferViews(ID3D12Device* device, DX12Descriptors& descriptors);

        /// @brief 指定キーの描画先が目標寸法と一致して利用可能か確認する
        bool HasTargetWithSize(const RenderTarget* key, int width, int height) const;

        /// @brief 指定したキーのビューのテクスチャを、指定寸法に揃える。実体は次に描くときに作り直す
        /// @return ビューのテクスチャ。キーが null か寸法が 0 以下なら nullptr
        ViewTextures* EnsureTarget(const RenderTarget* key, int width, int height);

        ViewTextures* FindTarget(const RenderTarget* key);
        const ViewTextures* FindTarget(const RenderTarget* key) const;

        /// @brief BackBuffer をクライアント領域に合わせて再作成する
        /// @pre Direct Queue が既存の描画資源を使い終わっていること
        void ResizeBackBuffers(ID3D12Device* device, DX12Descriptors& descriptors, int width, int height);

        void TransitionTargetsForOverlay(ID3D12GraphicsCommandList* cmd, std::span<ViewTextures* const> drawnTargets);
        D3D12_CPU_DESCRIPTOR_HANDLE PrepareBackBufferForOverlay(ID3D12GraphicsCommandList* cmd,
            const DX12Descriptors& descriptors, bool clearBackBuffer);
        /// @pre source の FinalColor が描画済み
        void RecordBackBufferCopy(ID3D12GraphicsCommandList* commandList, const DX12Descriptors& descriptors,
            ViewTextures& source, bool keepAsRenderTarget);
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
            stats.shadowMapCount = m_targets.size();
        }
#endif

    private:
        // SwapChain から全 BackBuffer の参照を取得し直す
        void GetBackBuffers();
        // 現在の BackBuffer を指定した状態間で遷移する
        void TransitionBackBuffer(ID3D12GraphicsCommandList* cmd, D3D12_RESOURCE_STATES before,
            D3D12_RESOURCE_STATES after) const;

        static constexpr int MAX_BACKBUFFER_COUNT = 3;
        ComPtr<IDXGISwapChain4> m_swapChain;
        ComPtr<ID3D12Resource> m_backBuffers[MAX_BACKBUFFER_COUNT];
        int m_backBufferRtvIndices[MAX_BACKBUFFER_COUNT] = { -1, -1, -1 }; // リサイズ後も同じ RTV 位置へ作り直す
        bool m_allowTearing = false;                    // CreateSwapChain で判定し、ResizeBuffers と Present のフラグにも使う
        std::unordered_map<const RenderTarget*, std::unique_ptr<ViewTextures>> m_targets;    // キーはメインスレッド所有の RenderTarget。値は読まない
    };
}

#endif // _DX12_PRESENTATION_H_
