/*=============================================================================

 File   : DX12Device.cpp
 Desc   : デバイス、Direct Queue、共有フェンスを管理する。

------------------------------------------------------------------------------

 Date   : 2026/11/07
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Graphics/DX12Device.h"

#include "Graphics/DX12Support.h"
#include "Log/Logger.h"

#include <dxgidebug.h>

using namespace Hestia;

namespace
{
    bool TryCreateQualifiedDevice(IDXGIAdapter* adapter, ComPtr<ID3D12Device>& outDevice)
    {
        // Feature Level 12_0・Shader Model 6.6・Resource Binding Tier 3 をすべて満たす候補だけ採用する
        ComPtr<ID3D12Device> candidate;
        if (FAILED(D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(candidate.GetAddressOf()))))
            return false;

        D3D12_FEATURE_DATA_SHADER_MODEL shaderModel{ D3D_SHADER_MODEL_6_6 };
        if (FAILED(candidate->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &shaderModel, sizeof(shaderModel))) ||
            shaderModel.HighestShaderModel < D3D_SHADER_MODEL_6_6)
            return false;

        D3D12_FEATURE_DATA_D3D12_OPTIONS options{};
        if (FAILED(candidate->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &options, sizeof(options))) ||
            options.ResourceBindingTier < D3D12_RESOURCE_BINDING_TIER_3)
            return false;

        outDevice = std::move(candidate);
        return true;
    }
}

bool DX12Device::CreateDevice(ComPtr<IDXGIFactory7>& dxgiFactory)
{
    HRESULT hr = S_OK;

    // デバッグレイヤーの有効化
#if HESTIA_DEVELOPMENT

    ComPtr<ID3D12Debug> debugController;
    if (SUCCEEDED(
        D3D12GetDebugInterface(
            IID_PPV_ARGS(debugController.GetAddressOf()))))
    {
        debugController->EnableDebugLayer();
    }

#endif

    // Deviceの作成
    hr = CreateDXGIFactory1(IID_PPV_ARGS(dxgiFactory.GetAddressOf()));
    if (!CheckDX12Result(hr, L"Failed to create DXGI factory.")) return false;

    // 高性能順にハードウェアアダプタを検査し、最低要件を満たす最初の候補を選ぶ
    for (UINT i = 0;; ++i)
    {
        ComPtr<IDXGIAdapter4> adapter;
        if (FAILED(dxgiFactory->EnumAdapterByGpuPreference(
            i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(adapter.GetAddressOf()))))
            break;

        DXGI_ADAPTER_DESC3 desc{};
        adapter->GetDesc3(&desc);
        if (desc.Flags & DXGI_ADAPTER_FLAG3_SOFTWARE)
            continue;

        if (TryCreateQualifiedDevice(adapter.Get(), m_Device))
            break;
    }

    // 有効なハードウェアがない場合は、テスト・ヘッドレス検証向けに WARP を同条件で検査する
    if (!m_Device)
    {
        ComPtr<IDXGIAdapter4> warpAdapter;
        if (SUCCEEDED(dxgiFactory->EnumWarpAdapter(IID_PPV_ARGS(warpAdapter.GetAddressOf()))))
            TryCreateQualifiedDevice(warpAdapter.Get(), m_Device);
    }

    if (!m_Device)
    {
        Logger::Fatal("No Direct3D 12 adapter meets the minimum requirements (Feature Level 12_0, Shader Model 6.6, Resource Binding Tier 3).");
        return false;
    }

    return true;
}

bool DX12Device::CreateQueue()
{
    HRESULT hr;
    // CommandQueueの作成
    D3D12_COMMAND_QUEUE_DESC queueDesc{};
    queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    queueDesc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
    queueDesc.NodeMask = 0;
    queueDesc.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;

    hr = m_Device->CreateCommandQueue(
        &queueDesc, IID_PPV_ARGS(m_CommandQueue.GetAddressOf()));

    if (!CheckDX12Result(hr, L"Failed to create command queue.")) return false;

    return true;
}

bool DX12Device::CreateFence()
{
    HRESULT hr;
    // Fenceの作成
    hr = m_Device->CreateFence(
        0,
        D3D12_FENCE_FLAG_NONE,
        IID_PPV_ARGS(m_Fence.GetAddressOf()));
    if (!CheckDX12Result(hr, L"Failed to create fence.")) return false;

    // FenceEventの作成
    m_FenceEvent = CreateEvent(nullptr, FALSE, FALSE, nullptr);
    if (!m_FenceEvent) return false;


    if (!CheckDX12Result(m_Fence->Signal(0), L"Failed to initialize fence.")) return false;

    return true;
}

bool DX12Device::WaitForGPU()
{
    if (!m_CommandQueue || !m_Fence)
        return true;

    const UINT64 fenceValue = NextFenceValue();
    if (FAILED(m_CommandQueue->Signal(m_Fence.Get(), fenceValue)))
        return false;

    if (m_Fence->GetCompletedValue() >= fenceValue)
        return true;

    // 途中まで初期化された状態でも、フェンスを待ってから資源を解放する。
    HANDLE eventHandle = m_FenceEvent;
    const bool ownsEvent = eventHandle == nullptr;
    if (ownsEvent)
        eventHandle = CreateEvent(nullptr, FALSE, FALSE, nullptr);
    if (!eventHandle)
        return false;

    const bool eventSet = SUCCEEDED(m_Fence->SetEventOnCompletion(fenceValue, eventHandle));
    const bool completed = eventSet &&
        WaitForSingleObject(eventHandle, INFINITE) == WAIT_OBJECT_0 &&
        m_Fence->GetCompletedValue() >= fenceValue;
    if (ownsEvent)
        CloseHandle(eventHandle);

    return completed;
}
void DX12Device::Finalize()
{
    // Queue を待った後に呼び出し、次回初期化に備えて番号も戻す。
    m_CommandQueue.Reset();
    m_Fence.Reset();
    m_Device.Reset();
    if (m_FenceEvent)
    {
        CloseHandle(m_FenceEvent);
        m_FenceEvent = nullptr;
    }
    m_globalFenceValue = 0;
}
