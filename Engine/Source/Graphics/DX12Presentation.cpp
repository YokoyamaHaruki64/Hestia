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

using namespace Hestia;

ID3D12Resource* OverlayContext::GetColor(const RenderTarget* target) const
{
    const auto* found = m_presentation ? m_presentation->FindTarget(target) : nullptr;
    return found ? found->m_color.Get() : nullptr;
}

void DXRenderTarget::TransitionColor(ID3D12GraphicsCommandList* cmd, D3D12_RESOURCE_STATES state)
{
    if (!m_color || m_colorState == state)
        return;

    const auto barrier = CD3DX12_RESOURCE_BARRIER::Transition(m_color.Get(), m_colorState, state);
    cmd->ResourceBarrier(1, &barrier);
    m_colorState = state;
}

void DXRenderTarget::TransitionDepth(ID3D12GraphicsCommandList* cmd, D3D12_RESOURCE_STATES state)
{
    if (!m_depth || m_depthState == state)
        return;

    const auto barrier = CD3DX12_RESOURCE_BARRIER::Transition(m_depth.Get(), m_depthState, state);
    cmd->ResourceBarrier(1, &barrier);
    m_depthState = state;
}

bool DX12Presentation::CreateSwapChain(IDXGIFactory7* dxgiFactory, ID3D12CommandQueue* queue, HWND hWnd,
    int width, int height)
{
    HRESULT hr;
    // SwapChainの作成
    BOOL allowTearing = FALSE;

    dxgiFactory->CheckFeatureSupport(
        DXGI_FEATURE_PRESENT_ALLOW_TEARING,
        &allowTearing,
        sizeof(allowTearing));

    m_AllowTearing = allowTearing == TRUE;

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
    desc.Flags = m_AllowTearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;

    ComPtr<IDXGISwapChain1> swapChain;
    hr = dxgiFactory->CreateSwapChainForHwnd(
        queue,
        hWnd,
        &desc,
        nullptr,
        nullptr,
        swapChain.GetAddressOf());
    if (!CheckDX12Result(hr, L"Failed to create swap chain.")) return false;
    if (!CheckDX12Result(swapChain.As(&m_SwapChain), L"Failed to query swap chain.")) return false;

    // 起動モードは App が管理し、DXGI の Alt+Enter による切り替えを抑止する
    if (!CheckDX12Result(dxgiFactory->MakeWindowAssociation(hWnd, DXGI_MWA_NO_ALT_ENTER),
        L"Failed to configure swap chain window association."))
        return false;
    return GetBackBuffers();
}

bool DX12Presentation::GetBackBuffers()
{
    for (UINT index = 0; index < MAX_BACKBUFFER_COUNT; ++index)
    {
        const auto hr = m_SwapChain->GetBuffer(index, IID_PPV_ARGS(m_BackBuffers[index].GetAddressOf()));
        if (!CheckDX12Result(hr, L"Failed to get back buffer.")) return false;
    }
    return true;
}

bool DX12Presentation::CreateBackBufferViews(ID3D12Device* device, DX12Descriptors& descriptors)
{
    for (size_t index = 0; index < MAX_BACKBUFFER_COUNT; ++index)
    {
        auto& rtvIndex = m_backBufferRtvIndices[index];
        auto* buffer = m_BackBuffers[index].Get();
        if (rtvIndex >= 0)
            device->CreateRenderTargetView(buffer, nullptr, descriptors.GetRTVHandle(rtvIndex));
        else if (!descriptors.CreateRenderTargetView(device, buffer, rtvIndex))
            return false;
    }
    return true;
}

bool DX12Presentation::HasTargetWithSize(const RenderTarget* key, int width, int height) const
{
    const auto* target = FindTarget(key);
    return target && target->m_color &&
        target->m_viewport.Width == static_cast<float>(width) &&
        target->m_viewport.Height == static_cast<float>(height);
}

DXRenderTarget* DX12Presentation::EnsureColorTarget(ID3D12Device* device, DX12Descriptors& descriptors,
    const RenderTarget* key, int width, int height)
{
    if (!key || width <= 0 || height <= 0)
        return nullptr;

    auto& entry = m_targets[key];
    if (!entry)
        entry = std::make_unique<DXRenderTarget>();

    DXRenderTarget& target = *entry;
    if (target.m_color &&
        target.m_viewport.Width == static_cast<float>(width) &&
        target.m_viewport.Height == static_cast<float>(height))
        return &target;

    const DXGI_FORMAT colorFormat = key->GetColorFormat() != DXGI_FORMAT_UNKNOWN
        ? key->GetColorFormat() : DXGI_FORMAT_R8G8B8A8_UNORM;
    const DXGI_FORMAT depthFormat = key->GetDepthFormat() != DXGI_FORMAT_UNKNOWN
        ? key->GetDepthFormat() : DXGI_FORMAT_D24_UNORM_S8_UINT;

    // 確保に失敗したときに以前の描画先を使えるよう、資源を先に揃える
    const CD3DX12_HEAP_PROPERTIES heap(D3D12_HEAP_TYPE_DEFAULT);
    const auto colorDesc = CD3DX12_RESOURCE_DESC::Tex2D(colorFormat, width, height,
        1, 1, 1, 0, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
    const CD3DX12_CLEAR_VALUE colorClear(colorDesc.Format, CLEAR_COLOR);
    ComPtr<ID3D12Resource> color;
    const auto colorResult = device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &colorDesc,
        D3D12_RESOURCE_STATE_RENDER_TARGET, &colorClear, IID_PPV_ARGS(color.GetAddressOf()));
    if (!CheckDX12Result(colorResult, L"Failed to create render target."))
        return nullptr;

    const auto depthDesc = CD3DX12_RESOURCE_DESC::Tex2D(depthFormat, width, height,
        1, 1, 1, 0, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);
    const CD3DX12_CLEAR_VALUE depthClear(depthDesc.Format, 1.0f, 0);
    ComPtr<ID3D12Resource> depth;
    const auto depthResult = device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &depthDesc,
        D3D12_RESOURCE_STATE_DEPTH_WRITE, &depthClear, IID_PPV_ARGS(depth.GetAddressOf()));
    if (!CheckDX12Result(depthResult, L"Failed to create depth stencil."))
        return nullptr;

    // 既存のスロットに新しい資源を結び付ける
    if (target.m_rtv >= 0)
        device->CreateRenderTargetView(color.Get(), nullptr, descriptors.GetRTVHandle(target.m_rtv));
    else if (!descriptors.CreateRenderTargetView(device, color.Get(), target.m_rtv))
        return nullptr;

    int dsvIndex = target.m_dsvs.empty() ? -1 : target.m_dsvs[0];
    if (dsvIndex >= 0)
        device->CreateDepthStencilView(depth.Get(), nullptr, descriptors.GetDSVHandle(dsvIndex));
    else
    {
        if (!descriptors.CreateDepthStencilView(device, depth.Get(), dsvIndex))
            return nullptr;
        target.m_dsvs.push_back(dsvIndex);
    }

    target.m_color = std::move(color);
    target.m_depth = std::move(depth);

    // 各ビューの描画範囲を新しい資源の寸法に合わせる
    target.m_viewport = { 0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height), 0.0f, 1.0f };
    target.m_scissor = { 0, 0, width, height };
    target.m_colorState = D3D12_RESOURCE_STATE_RENDER_TARGET;
    target.m_depthState = D3D12_RESOURCE_STATE_DEPTH_WRITE;
    return &target;
}

DXRenderTarget* DX12Presentation::EnsureShadowMap(ID3D12Device* device, DX12Descriptors& descriptors,
    const RenderTarget* ownerKey)
{
    if (!ownerKey)
        return nullptr;

    auto& entry = m_shadowMaps[ownerKey];
    if (entry && entry->m_depth)
        return entry.get();

    // Color の寸法変更とは独立して同じ深度配列を使う
    const auto heap = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_DEFAULT);
    const auto desc = CD3DX12_RESOURCE_DESC::Tex2D(DXGI_FORMAT_R32_TYPELESS, DX12_SHADOW_MAP_SIZE,
        DX12_SHADOW_MAP_SIZE, 4, 1, 1, 0, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);
    const CD3DX12_CLEAR_VALUE clear(DX12_SHADOW_DEPTH_FORMAT, 1.0f, 0);
    auto shadow = std::make_unique<DXRenderTarget>();
    if (!CheckDX12Result(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
        D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, &clear, IID_PPV_ARGS(shadow->m_depth.GetAddressOf())),
        L"Failed to create shadow map."))
        return nullptr;

    // カスケードごとの DSV と全スライスを読む SRV を作る
    D3D12_DEPTH_STENCIL_VIEW_DESC dsv{};
    dsv.Format = DX12_SHADOW_DEPTH_FORMAT;
    dsv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2DARRAY;
    dsv.Texture2DArray.ArraySize = 1;
    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Format = DX12_SHADOW_SRV_FORMAT;
    srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.Texture2DArray.MipLevels = 1;
    srv.Texture2DArray.ArraySize = 4;

    auto* resource = shadow->m_depth.Get();
    shadow->m_dsvs.resize(4, -1);
    for (UINT slice = 0; slice < 4; ++slice)
    {
        dsv.Texture2DArray.FirstArraySlice = slice;
        if (!descriptors.CreateDepthStencilView(device, resource, shadow->m_dsvs[slice], &dsv))
            return nullptr;
    }
    if (!descriptors.CreateShaderResourceView(device, resource, shadow->m_depthSrvIndex, &srv))
        return nullptr;

    shadow->m_viewport = { 0.0f, 0.0f, static_cast<float>(DX12_SHADOW_MAP_SIZE), static_cast<float>(DX12_SHADOW_MAP_SIZE), 0.0f, 1.0f };
    shadow->m_scissor = { 0, 0, static_cast<LONG>(DX12_SHADOW_MAP_SIZE), static_cast<LONG>(DX12_SHADOW_MAP_SIZE) };
    shadow->m_depthState = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

    entry = std::move(shadow);
    return entry.get();
}

DXRenderTarget* DX12Presentation::FindTarget(const RenderTarget* key)
{
    const auto found = m_targets.find(key);
    return found != m_targets.end() ? found->second.get() : nullptr;
}

const DXRenderTarget* DX12Presentation::FindTarget(const RenderTarget* key) const
{
    const auto found = m_targets.find(key);
    return found != m_targets.end() ? found->second.get() : nullptr;
}

bool DX12Presentation::ResizeBackBuffers(ID3D12Device* device, DX12Descriptors& descriptors, int width, int height)
{
    // GPU 待機後に BackBuffer の参照を手放し、Flip Model のまま寸法を変更する
    for (auto& buffer : m_BackBuffers)
        buffer.Reset();
    const UINT flags = m_AllowTearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
    const auto hr = m_SwapChain->ResizeBuffers(0, static_cast<UINT>(width), static_cast<UINT>(height),
        DXGI_FORMAT_UNKNOWN, flags);
    if (!CheckDX12Result(hr, L"Failed to resize swap chain.") || !GetBackBuffers())
        return false;

    return CreateBackBufferViews(device, descriptors);
}

void DX12Presentation::BeginDraw(ID3D12GraphicsCommandList* cmd, const DX12Descriptors& descriptors,
    DXRenderTarget& target)
{
    if (!target.m_color || !target.m_depth || target.m_rtv < 0 || target.m_dsvs.empty())
        return;

    // 直前の参照が終わった後に、同じ Queue 上で描画先へ戻す
    target.TransitionColor(cmd, D3D12_RESOURCE_STATE_RENDER_TARGET);
    target.TransitionDepth(cmd, D3D12_RESOURCE_STATE_DEPTH_WRITE);

    // Viewport と ScissorRect の設定
    cmd->RSSetViewports(1, &target.m_viewport);
    cmd->RSSetScissorRects(1, &target.m_scissor);

    // RenderTarget と DepthStencil の設定
    const auto rtvHandle = descriptors.GetRTVHandle(target.m_rtv);
    const auto dsvHandle = descriptors.GetDSVHandle(target.m_dsvs[0]);
    cmd->OMSetRenderTargets(1, &rtvHandle, FALSE, &dsvHandle);

    // このビューの Color と Depth をクリアする
    cmd->ClearRenderTargetView(rtvHandle, CLEAR_COLOR, 0, nullptr);
    cmd->ClearDepthStencilView(dsvHandle, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);
}

void DX12Presentation::TransitionTargetsForOverlay(ID3D12GraphicsCommandList* cmd,
    std::span<DXRenderTarget* const> drawnTargets)
{
    for (auto* target : drawnTargets)
    {
        if (target)
            target->TransitionColor(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }
}

D3D12_CPU_DESCRIPTOR_HANDLE DX12Presentation::PrepareBackBufferForOverlay(ID3D12GraphicsCommandList* cmd,
    const DX12Descriptors& descriptors, bool clearBackBuffer)
{
    const auto index = m_SwapChain->GetCurrentBackBufferIndex();
    const auto barrier = CD3DX12_RESOURCE_BARRIER::Transition(m_BackBuffers[index].Get(),
        D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
    cmd->ResourceBarrier(1, &barrier);

    const auto rtv = descriptors.GetRTVHandle(m_backBufferRtvIndices[index]);
    if (clearBackBuffer)
    {
        constexpr float background[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
        cmd->ClearRenderTargetView(rtv, background, 0, nullptr);
    }
    cmd->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    return rtv;
}

void DX12Presentation::RecordBackBufferCopy(ID3D12GraphicsCommandList* commandList,
    const DX12Descriptors& descriptors, DXRenderTarget& source, bool keepAsRenderTarget)
{
    if (!source.m_color)
        return;

    // ランタイムの描画出力を BackBuffer へコピーする
    auto* color = source.m_color.Get();
    const size_t backBufferIndex = m_SwapChain->GetCurrentBackBufferIndex();

    source.TransitionColor(commandList, D3D12_RESOURCE_STATE_COPY_SOURCE);
    const auto toDest = CD3DX12_RESOURCE_BARRIER::Transition(
        m_BackBuffers[backBufferIndex].Get(),
        D3D12_RESOURCE_STATE_PRESENT,
        D3D12_RESOURCE_STATE_COPY_DEST);
    commandList->ResourceBarrier(1, &toDest);

    commandList->CopyResource(
        m_BackBuffers[backBufferIndex].Get(),
        color);

    if (keepAsRenderTarget)
    {
        // 後続のオーバーレイ描画に備えて BackBuffer を RTV、コピー元を SRV 状態にする
        source.TransitionColor(commandList, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        const auto toRenderTarget = CD3DX12_RESOURCE_BARRIER::Transition(
            m_BackBuffers[backBufferIndex].Get(),
            D3D12_RESOURCE_STATE_COPY_DEST,
            D3D12_RESOURCE_STATE_RENDER_TARGET);
        commandList->ResourceBarrier(1, &toRenderTarget);
        const auto rtv = descriptors.GetRTVHandle(m_backBufferRtvIndices[backBufferIndex]);
        commandList->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
        return;
    }

    source.TransitionColor(commandList, D3D12_RESOURCE_STATE_RENDER_TARGET);
    const auto toPresent = CD3DX12_RESOURCE_BARRIER::Transition(
        m_BackBuffers[backBufferIndex].Get(),
        D3D12_RESOURCE_STATE_COPY_DEST,
        D3D12_RESOURCE_STATE_PRESENT);
    commandList->ResourceBarrier(1, &toPresent);
}

void DX12Presentation::EndOverlayDraw(ID3D12GraphicsCommandList* cmd)
{
    const auto index = m_SwapChain->GetCurrentBackBufferIndex();
    const auto barrier = CD3DX12_RESOURCE_BARRIER::Transition(m_BackBuffers[index].Get(),
        D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
    cmd->ResourceBarrier(1, &barrier);
}

D3D12_CPU_DESCRIPTOR_HANDLE DX12Presentation::GetCurrentBackBufferRtv(const DX12Descriptors& descriptors) const
{
    const auto index = m_SwapChain->GetCurrentBackBufferIndex();
    return descriptors.GetRTVHandle(m_backBufferRtvIndices[index]);
}

bool DX12Presentation::Present()
{
    const UINT presentFlags = m_AllowTearing ? DXGI_PRESENT_ALLOW_TEARING : 0;
    const HRESULT result = m_SwapChain->Present(0, presentFlags);
    if (SUCCEEDED(result))
        return true;

    // 表示に失敗した SwapChain への描画を継続しないよう結果を返す
    Logger::Error(std::format("SwapChain Present failed ({:#010X})", static_cast<uint32_t>(result)));
    return false;
}

void DX12Presentation::Finalize()
{
    // GPU 完了後に描画先を解放する
    m_targets.clear();
    m_shadowMaps.clear();
    for (auto& backBuffer : m_BackBuffers)
        backBuffer.Reset();
    m_SwapChain.Reset();
    for (auto& index : m_backBufferRtvIndices)
        index = -1;
    m_AllowTearing = false;
}
