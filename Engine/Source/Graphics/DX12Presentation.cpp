/*=============================================================================

 File   : DX12Presentation.cpp
 Desc   : SwapChain、描画先、Depth、Present を管理する。

------------------------------------------------------------------------------

 Date   : 2026/11/07
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Graphics/DX12Presentation.h"

#include "Graphics/DX12Descriptors.h"
#include "Graphics/DX12Support.h"
#include "Graphics/OverlayHook.h"
#include "Graphics/RenderTarget.h"
#include "D3DX12/d3dx12.h"
#include "Log/Logger.h"

#include <format>

namespace Hestia
{
    ID3D12Resource* OverlayContext::GetColor(const RenderTarget* target) const
    {
        auto* found = presentation ? presentation->FindTarget(target) : nullptr;
        const auto* image = found ? found->FindImage(ViewTextureId::FinalColor) : nullptr;
        return image ? image->resource.Get() : nullptr;
    }

    void DX12Presentation::CreateSwapChain(IDXGIFactory7* dxgiFactory, ID3D12CommandQueue* queue, HWND hWnd,
        int width, int height)
    {
        // SwapChainの作成
        BOOL allowTearing = FALSE;

        dxgiFactory->CheckFeatureSupport(
            DXGI_FEATURE_PRESENT_ALLOW_TEARING,
            &allowTearing,
            sizeof(allowTearing));

        // 対応環境では SwapChain・ResizeBuffers・Present のすべてに ALLOW_TEARING を指定する
        m_allowTearing = allowTearing == TRUE;

        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = width;
        desc.Height = height;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.Stereo = FALSE;

        desc.SampleDesc.Count = 1;
        desc.SampleDesc.Quality = 0;

        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = MAX_BACKBUFFER_COUNT;

        desc.Scaling = DXGI_SCALING_STRETCH;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        desc.Flags = m_allowTearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;

        ComPtr<IDXGISwapChain1> swapChain;
        CheckDX12Result(dxgiFactory->CreateSwapChainForHwnd(queue, hWnd, &desc, nullptr, nullptr,
            swapChain.GetAddressOf()), "Failed to create swap chain.");
        CheckDX12Result(swapChain.As(&m_swapChain), "Failed to query swap chain.");

        // 起動モードは App が管理し、DXGI の Alt+Enter による切り替えを抑止する
        CheckDX12Result(dxgiFactory->MakeWindowAssociation(hWnd, DXGI_MWA_NO_ALT_ENTER),
            "Failed to configure swap chain window association.");
        GetBackBuffers();
    }

    void DX12Presentation::GetBackBuffers()
    {
        for (UINT index = 0; index < MAX_BACKBUFFER_COUNT; ++index)
            CheckDX12Result(m_swapChain->GetBuffer(index, IID_PPV_ARGS(m_backBuffers[index].GetAddressOf())),
                "Failed to get back buffer.");
    }

    void DX12Presentation::CreateBackBufferViews(ID3D12Device* device, DX12Descriptors& descriptors)
    {
        // 2回目以降は割り当て済みのスロットへ作り直す
        for (size_t index = 0; index < MAX_BACKBUFFER_COUNT; ++index)
            descriptors.CreateRenderTargetView(device, m_backBuffers[index].Get(), m_backBufferRtvIndices[index]);
    }

    ViewTextures* DX12Presentation::EnsureTarget(const RenderTarget* key, int width, int height)
    {
        if (!key || width <= 0 || height <= 0)
            return nullptr;

        auto& target = m_targets[key];
        target.SetSize(width, height);
        return &target;
    }

    ViewTextures* DX12Presentation::FindTarget(const RenderTarget* key)
    {
        const auto found = m_targets.find(key);
        return found != m_targets.end() ? &found->second : nullptr;
    }

    void DX12Presentation::ResizeBackBuffers(ID3D12Device* device, DX12Descriptors& descriptors, int width, int height)
    {
        // GPU 待機後に BackBuffer の参照を手放し、Flip Model のまま寸法を変更する
        for (auto& buffer : m_backBuffers)
            buffer.Reset();
        const UINT flags = m_allowTearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
        CheckDX12Result(m_swapChain->ResizeBuffers(0, static_cast<UINT>(width), static_cast<UINT>(height),
            DXGI_FORMAT_UNKNOWN, flags), "Failed to resize swap chain.");
        GetBackBuffers();
        CreateBackBufferViews(device, descriptors);
    }

    D3D12_CPU_DESCRIPTOR_HANDLE DX12Presentation::BeginOutput(ID3D12GraphicsCommandList* commandList,
        const DX12Descriptors& descriptors, ViewTextures* source)
    {
        const auto index = m_swapChain->GetCurrentBackBufferIndex();
        const auto rtv = descriptors.GetRTVHandle(m_backBufferRtvIndices[index]);
        if (source)
        {
            // コピー元は、オーバーレイが SRV として読める状態に戻す
            source->Transition(commandList, ViewTextureId::FinalColor, D3D12_RESOURCE_STATE_COPY_SOURCE);
            TransitionBackBuffer(commandList, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_DEST);
            commandList->CopyResource(m_backBuffers[index].Get(),
                source->FindImage(ViewTextureId::FinalColor)->resource.Get());
            source->Transition(commandList, ViewTextureId::FinalColor, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            TransitionBackBuffer(commandList, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_RENDER_TARGET);
        }
        else
        {
            constexpr float BACKGROUND[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
            TransitionBackBuffer(commandList, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
            commandList->ClearRenderTargetView(rtv, BACKGROUND, 0, nullptr);
        }
        commandList->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
        return rtv;
    }

    void DX12Presentation::EndOutput(ID3D12GraphicsCommandList* commandList)
    {
        TransitionBackBuffer(commandList, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
    }

    void DX12Presentation::TransitionBackBuffer(ID3D12GraphicsCommandList* commandList, D3D12_RESOURCE_STATES before,
        D3D12_RESOURCE_STATES after) const
    {
        const auto barrier = CD3DX12_RESOURCE_BARRIER::Transition(
            m_backBuffers[m_swapChain->GetCurrentBackBufferIndex()].Get(), before, after);
        commandList->ResourceBarrier(1, &barrier);
    }

    void DX12Presentation::Present()
    {
        const UINT presentFlags = m_allowTearing ? DXGI_PRESENT_ALLOW_TEARING : 0;
        CheckDX12Result(m_swapChain->Present(0, presentFlags), "SwapChain Present failed.");
    }

    void DX12Presentation::Finalize()
    {
        // GPU 完了後に描画先を解放する
        m_targets.clear();
        for (auto& backBuffer : m_backBuffers)
            backBuffer.Reset();
        m_swapChain.Reset();
        for (auto& index : m_backBufferRtvIndices)
            index = NO_DESCRIPTOR;
        m_allowTearing = false;
    }
}
