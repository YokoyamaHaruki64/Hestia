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
#include <dxgi1_6.h>

namespace Hestia
{
    class DX12Descriptors;

    /// @brief ゲーム描画先と SwapChain の BackBuffer を管理する。
    class DX12Presentation
    {
    public:
        bool CreateSwapChain(IDXGIFactory7* dxgiFactory, ID3D12CommandQueue* queue, HWND hWnd, int width, int height);
        bool CreateTargets(ID3D12Device* device, DX12Descriptors& descriptors, int width, int height);
        /// @brief BackBuffer をクライアント領域に合わせて再作成する
        /// @pre Direct Queue が既存の描画資源を使い終わっていること
        bool ResizeBackBuffers(ID3D12Device* device, DX12Descriptors& descriptors, int width, int height);
        void BeginDraw(ID3D12GraphicsCommandList* cmd, const DX12Descriptors& descriptors);
        void RecordBackBufferCopy(ID3D12GraphicsCommandList* commandList);
#if HESTIA_EDITOR
        bool CreateBackBufferViews(ID3D12Device* device, DX12Descriptors& descriptors);
        ID3D12Resource* GetSceneColor() const { return m_sceneColor.Get(); }
        void BeginEditorDraw(ID3D12GraphicsCommandList* cmd, const DX12Descriptors& descriptors,
            bool drewScene, bool presentMain);
        void EndEditorDraw(ID3D12GraphicsCommandList* cmd);
#endif
        void Present();
        void Finalize();

    private:
        bool GetBackBuffers();

        static constexpr int MAX_BACKBUFFER_COUNT = 2;
        static constexpr float CLEAR_COLOR[4] = { 0.1f, 0.4f, 0.5f, 1.0f };
        ComPtr<IDXGISwapChain4> m_SwapChain;
        ComPtr<ID3D12Resource> m_BackBuffers[MAX_BACKBUFFER_COUNT];
#if HESTIA_EDITOR
        int m_backBufferRtvIndices[MAX_BACKBUFFER_COUNT] = { -1, -1 };
        bool m_sceneColorReadable = false;
#endif
        bool m_AllowTearing = false;
        ComPtr<ID3D12Resource> m_sceneColor;
        ComPtr<ID3D12Resource> m_depth;
        int m_sceneColorRtv = -1;
        int m_depthDsv = -1;
        D3D12_VIEWPORT m_Viewport{};
        D3D12_RECT m_ScissorRect{};
    };
}

#endif // _DX12_PRESENTATION_H_
