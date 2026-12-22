/*=============================================================================

 File   : DX12Device.cpp
 Desc   : デバイス、Direct Queue、共有フェンスを管理する。

------------------------------------------------------------------------------

 Date   : 2026/11/07
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Profiler/ProfilerConfig.h"
#include "Graphics/DX12Device.h"

#include "Graphics/DX12Support.h"
#include "Log/Logger.h"

namespace Hestia
{
    namespace
    {
        // アダプタが最低デバイス要件を満たす場合だけ Device を作成して返す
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

    void DX12Device::CreateDevice(ComPtr<IDXGIFactory7>& dxgiFactory, bool forceWarp, bool debugLayer)
    {
        // デバッグレイヤーの有効化。記録の CPU 時間が大きく伸びるため、性能の計測では切れるようにする
#if HESTIA_DEVELOPMENT

        ComPtr<ID3D12Debug> debugController;
        if (debugLayer && SUCCEEDED(
            D3D12GetDebugInterface(
                IID_PPV_ARGS(debugController.GetAddressOf()))))
        {
            debugController->EnableDebugLayer();
        }

#else
        (void)debugLayer;
#endif

        // Deviceの作成
        CheckDX12Result(CreateDXGIFactory1(IID_PPV_ARGS(dxgiFactory.GetAddressOf())), "Failed to create DXGI factory.");

        // 高性能順にハードウェアアダプタを検査し、最低要件を満たす最初の候補を選ぶ
        for (UINT i = 0; !forceWarp; ++i)
        {
            ComPtr<IDXGIAdapter4> adapter;
            if (FAILED(dxgiFactory->EnumAdapterByGpuPreference(
                i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(adapter.GetAddressOf()))))
                break;

            DXGI_ADAPTER_DESC3 desc{};
            adapter->GetDesc3(&desc);
            if (desc.Flags & DXGI_ADAPTER_FLAG3_SOFTWARE)
                continue;

            if (TryCreateQualifiedDevice(adapter.Get(), m_device))
            {
#if HESTIA_PROFILER_ENABLED
                m_adapter = std::move(adapter);
#endif
                break;
            }
        }

        // 有効なハードウェアがない場合は、テスト・ヘッドレス検証向けに WARP を同条件で検査する
        if (!m_device)
        {
            ComPtr<IDXGIAdapter4> warpAdapter;
            if (SUCCEEDED(dxgiFactory->EnumWarpAdapter(IID_PPV_ARGS(warpAdapter.GetAddressOf()))) &&
                TryCreateQualifiedDevice(warpAdapter.Get(), m_device))
            {
#if HESTIA_PROFILER_ENABLED
                m_adapter = std::move(warpAdapter);
#endif
            }
        }

        if (!m_device)
            Logger::Fatal("No Direct3D 12 adapter meets the minimum requirements (Feature Level 12_0, Shader Model 6.6, Resource Binding Tier 3).");
    }

#if HESTIA_PROFILER_ENABLED
    void DX12Device::QueryLocalVideoMemory(std::uint64_t& usageBytes, std::uint64_t& budgetBytes) const
    {
        DXGI_QUERY_VIDEO_MEMORY_INFO info{};
        if (!m_adapter || FAILED(m_adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info)))
            info = {};
        usageBytes = info.CurrentUsage;
        budgetBytes = info.Budget;
    }
#endif

    void DX12Device::CreateQueue()
    {
        // CommandQueueの作成
        D3D12_COMMAND_QUEUE_DESC queueDesc{};
        queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        queueDesc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
        queueDesc.NodeMask = 0;
        queueDesc.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;
        CheckDX12Result(m_device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(m_commandQueue.GetAddressOf())),
            "Failed to create command queue.");

#if HESTIA_PROFILE_GPU
        // Timestamp非対応でもQueueは描画に使用する
        if (FAILED(m_commandQueue->GetTimestampFrequency(&m_timestampFrequency)))
            m_timestampFrequency = 0;
#endif
    }

    void DX12Device::CreateFence()
    {
        // Fenceと待機に使うイベントを作り、初期値を打っておく
        CheckDX12Result(m_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(m_fence.GetAddressOf())),
            "Failed to create fence.");

        m_fenceEvent = CreateEvent(nullptr, FALSE, FALSE, nullptr);
        if (!m_fenceEvent)
            Logger::Fatal("Failed to create fence event (Win32 " + std::to_string(GetLastError()) + ")");

        CheckDX12Result(m_fence->Signal(0), "Failed to initialize fence.");
    }

    void DX12Device::WaitForFenceValue(UINT64 fenceValue)
    {
        if (m_fence->GetCompletedValue() >= fenceValue)
            return;

        CheckDX12Result(m_fence->SetEventOnCompletion(fenceValue, m_fenceEvent), "Failed to set the fence event.");
        if (WaitForSingleObject(m_fenceEvent, INFINITE) != WAIT_OBJECT_0)
            Logger::Fatal("Failed to wait for the GPU (Win32 " + std::to_string(GetLastError()) + ")");
    }

    void DX12Device::WaitForGPU()
    {
        // 未初期化の Backend の終了では待つものがない
        if (!m_commandQueue || !m_fence)
            return;

        // 新しい番号を Signal し、すでに完了していれば待たずに戻る
        const UINT64 fenceValue = NextFenceValue();
        CheckDX12Result(m_commandQueue->Signal(m_fence.Get(), fenceValue), "Failed to signal the GPU wait.");
        if (m_fence->GetCompletedValue() >= fenceValue)
            return;

        CheckDX12Result(m_fence->SetEventOnCompletion(fenceValue, m_fenceEvent), "Failed to set the fence event.");
        if (WaitForSingleObject(m_fenceEvent, INFINITE) != WAIT_OBJECT_0)
            Logger::Fatal("Failed to wait for the GPU (Win32 " + std::to_string(GetLastError()) + ")");
    }
    void DX12Device::Finalize()
    {
        // Queue を待った後に呼び出し、次回初期化に備えて番号も戻す。
        m_commandQueue.Reset();
        m_fence.Reset();
        m_device.Reset();
        m_timestampFrequency = 0;
#if HESTIA_PROFILER_ENABLED
        m_adapter.Reset();
#endif
        if (m_fenceEvent)
        {
            CloseHandle(m_fenceEvent);
            m_fenceEvent = nullptr;
        }
        m_globalFenceValue = 0;
    }
}
