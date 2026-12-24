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
        const auto* found = presentation ? presentation->FindTarget(target) : nullptr;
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

    bool DX12Presentation::HasTargetWithSize(const RenderTarget* key, int width, int height) const
    {
        const auto* target = FindTarget(key);
        return target && target->GetScissor().right == width && target->GetScissor().bottom == height;
    }

    ViewTextures* DX12Presentation::EnsureTarget(const RenderTarget* key, int width, int height)
    {
        if (!key || width <= 0 || height <= 0)
            return nullptr;

        // 寸法が一致する既存の描画先はそのまま使う
        if (HasTargetWithSize(key, width, height))
            return FindTarget(key);

        // 実体は、次に描くときに RenderGraph の使い方に合わせて作る
        auto& target = m_targets[key];
        if (!target)
            target = std::make_unique<ViewTextures>();
        target->SetSize(width, height);
        return target.get();
    }

    ViewTextures* DX12Presentation::FindTarget(const RenderTarget* key)
    {
        return const_cast<ViewTextures*>(std::as_const(*this).FindTarget(key));
    }

    const ViewTextures* DX12Presentation::FindTarget(const RenderTarget* key) const
    {
        const auto found = m_targets.find(key);
        return found != m_targets.end() ? found->second.get() : nullptr;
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

    void DX12Presentation::TransitionTargetsForOverlay(ID3D12GraphicsCommandList* cmd,
        std::span<ViewTextures* const> drawnTargets)
    {
        // オーバーレイのフックが描画済みの Color を SRV として読めるようにする
        for (auto* target : drawnTargets)
        {
            if (target)
                target->Transition(cmd, ViewTextureId::FinalColor, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        }
    }

    D3D12_CPU_DESCRIPTOR_HANDLE DX12Presentation::PrepareBackBufferForOverlay(ID3D12GraphicsCommandList* cmd,
        const DX12Descriptors& descriptors, bool clearBackBuffer)
    {
        // コピー元がない場合に、BackBuffer を直接オーバーレイの描画先にする
        TransitionBackBuffer(cmd, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
        const auto rtv = GetCurrentBackBufferRtv(descriptors);
        if (clearBackBuffer)
        {
            constexpr float background[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
            cmd->ClearRenderTargetView(rtv, background, 0, nullptr);
        }
        cmd->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
        return rtv;
    }

    void DX12Presentation::RecordBackBufferCopy(ID3D12GraphicsCommandList* commandList,
        const DX12Descriptors& descriptors, ViewTextures& source, bool keepAsRenderTarget)
    {
        // ランタイムの描画出力を BackBuffer へコピーする
        auto* color = source.FindImage(ViewTextureId::FinalColor)->resource.Get();
        const size_t backBufferIndex = m_swapChain->GetCurrentBackBufferIndex();

        source.Transition(commandList, ViewTextureId::FinalColor, D3D12_RESOURCE_STATE_COPY_SOURCE);
        TransitionBackBuffer(commandList, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_DEST);

        commandList->CopyResource(
            m_backBuffers[backBufferIndex].Get(),
            color);

        if (keepAsRenderTarget)
        {
            // 後続のオーバーレイ描画に備えて BackBuffer を RTV、コピー元を SRV 状態にする
            source.Transition(commandList, ViewTextureId::FinalColor, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            TransitionBackBuffer(commandList, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_RENDER_TARGET);
            const auto rtv = GetCurrentBackBufferRtv(descriptors);
            commandList->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
            return;
        }

        // オーバーレイなしでは BackBuffer を Present 可能にする。コピー元は次のフレームの RenderGraph が遷移する
        TransitionBackBuffer(commandList, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PRESENT);
    }

    void DX12Presentation::EndOverlayDraw(ID3D12GraphicsCommandList* cmd)
    {
        TransitionBackBuffer(cmd, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
    }

    void DX12Presentation::TransitionBackBuffer(ID3D12GraphicsCommandList* cmd, D3D12_RESOURCE_STATES before,
        D3D12_RESOURCE_STATES after) const
    {
        const auto barrier = CD3DX12_RESOURCE_BARRIER::Transition(
            m_backBuffers[m_swapChain->GetCurrentBackBufferIndex()].Get(), before, after);
        cmd->ResourceBarrier(1, &barrier);
    }

    D3D12_CPU_DESCRIPTOR_HANDLE DX12Presentation::GetCurrentBackBufferRtv(const DX12Descriptors& descriptors) const
    {
        const auto index = m_swapChain->GetCurrentBackBufferIndex();
        return descriptors.GetRTVHandle(m_backBufferRtvIndices[index]);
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
            index = -1;
        m_allowTearing = false;
    }
}
