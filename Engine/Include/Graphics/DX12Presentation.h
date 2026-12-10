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

    /// @brief ビューの影を描画し、Forward で読み取る深度配列と Descriptor
    struct DX12ShadowMap
    {
        DXTexture m_texture;
        std::array<int, 4> m_dsv{ -1, -1, -1, -1 };
    };

    /// @brief 一つのビューの描画資源と描画範囲
    struct DX12ViewTarget
    {
        ComPtr<ID3D12Resource> m_color;
        ComPtr<ID3D12Resource> m_depth;
        int m_rtv = -1;
        int m_dsv = -1;
        DX12ShadowMap m_shadowMap;
        D3D12_VIEWPORT m_viewport{};
        D3D12_RECT m_scissor{};
        D3D12_RESOURCE_STATES m_colorState = D3D12_RESOURCE_STATE_RENDER_TARGET;
#if HESTIA_EDITOR
        D3D12_GPU_DESCRIPTOR_HANDLE m_editorSrv{};
#endif
    };

    /// @brief 各ビューの描画先と SwapChain の BackBuffer を管理する
    class DX12Presentation
    {
    public:
        bool CreateSwapChain(IDXGIFactory7* dxgiFactory, ID3D12CommandQueue* queue, HWND hWnd, int width, int height);
        /// @brief 指定したビューの描画資源と範囲を指定寸法に揃える
        /// @pre Direct Queue がそのビューの旧資源を使い終わっていること
        bool CreateTargets(ID3D12Device* device, DX12Descriptors& descriptors, DX12ViewTarget& target,
            int width, int height);
        /// @brief ビューに初回の影描画用の深度配列と DSV・SRV を用意する
        /// @return 資源を利用可能: true / 生成に失敗: false
        bool CreateShadowMap(ID3D12Device* device, DX12Descriptors& descriptors, DX12ShadowMap& shadowMap);
        /// @brief フレームの記録で使う描画先を借用する
        DX12ViewTarget& GetTarget(DX12View view);
        /// @brief BackBuffer をクライアント領域に合わせて再作成する
        /// @pre Direct Queue が既存の描画資源を使い終わっていること
        bool ResizeBackBuffers(ID3D12Device* device, DX12Descriptors& descriptors, int width, int height);
        void BeginDraw(ID3D12GraphicsCommandList* cmd, const DX12Descriptors& descriptors, DX12ViewTarget& target);
        void RecordBackBufferCopy(ID3D12GraphicsCommandList* commandList);
#if HESTIA_EDITOR
        bool CreateBackBufferViews(ID3D12Device* device, DX12Descriptors& descriptors);
        void BeginEditorDraw(ID3D12GraphicsCommandList* cmd, const DX12Descriptors& descriptors,
            const DX12ViewTextures& viewTextures, bool presentMain);
        void EndEditorDraw(ID3D12GraphicsCommandList* cmd);
#endif
        void Present();
        void Finalize();

    private:
        bool GetBackBuffers();
        static void TransitionColor(ID3D12GraphicsCommandList* cmd, DX12ViewTarget& target, D3D12_RESOURCE_STATES state);

        static constexpr int MAX_BACKBUFFER_COUNT = 2;
        static constexpr float CLEAR_COLOR[4] = { 0.1f, 0.4f, 0.5f, 1.0f };
        ComPtr<IDXGISwapChain4> m_SwapChain;
        ComPtr<ID3D12Resource> m_BackBuffers[MAX_BACKBUFFER_COUNT];
#if HESTIA_EDITOR
        int m_backBufferRtvIndices[MAX_BACKBUFFER_COUNT] = { -1, -1 };
#endif
        bool m_AllowTearing = false;
        std::array<DX12ViewTarget, static_cast<std::size_t>(DX12View::Count)> m_viewTargets;
    };
}

#endif // _DX12_PRESENTATION_H_
