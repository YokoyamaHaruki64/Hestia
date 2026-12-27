/*=============================================================================

 File   : DX12GpuTimer.cpp
 Desc   : GPU の区間を Timestamp で測り、Profiler へ提出する。

------------------------------------------------------------------------------

 Date   : 2026/12/28
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Graphics/DX12GpuTimer.h"

#if HESTIA_PROFILER_ENABLED && HESTIA_PROFILE_GPU

#include "D3DX12/d3dx12.h"
#include "Graphics/DX12Frames.h"
#include "Graphics/DX12Support.h"
#include "Profiler/Profiler.h"
#include <algorithm>
#include <numeric>
#include <utility>

namespace Hestia
{
    void DX12GpuTimer::Initialize(ID3D12Device* device, UINT64 frequency)
    {
        // Query を作れない環境でも、描画は計測なしで続ける
        const D3D12_QUERY_HEAP_DESC queryDesc{ D3D12_QUERY_HEAP_TYPE_TIMESTAMP, QUERY_COUNT, 0 };
        if (frequency == 0 || FAILED(device->CreateQueryHeap(&queryDesc, IID_PPV_ARGS(m_queries.GetAddressOf()))))
            return;

        m_tickMs = 1000.0 / static_cast<double>(frequency);
        const CD3DX12_HEAP_PROPERTIES heap(D3D12_HEAP_TYPE_READBACK);
        const auto buffer = CD3DX12_RESOURCE_DESC::Buffer(QUERY_COUNT * sizeof(UINT64));
        CheckDX12Result(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer,
            D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(m_readback.GetAddressOf())),
            "Failed to create the timestamp readback buffer.");
    }

    void DX12GpuTimer::Finalize()
    {
        m_queries.Reset();
        m_readback.Reset();
        m_frameId = 0;
    }

    bool DX12GpuTimer::BeginFrame(std::uint64_t frameId, ProfileRecordMode mode)
    {
        if (m_frameId != 0)
            Submit();

        m_frameId = m_queries && mode != ProfileRecordMode::Off ? frameId : 0;
        m_mode = mode;
        m_scopeCount.store(0, std::memory_order_relaxed);
        return m_frameId != 0;
    }

    void DX12GpuTimer::WriteFrameBegin(ID3D12GraphicsCommandList* commandList)
    {
        commandList->EndQuery(m_queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0);
    }

    void DX12GpuTimer::WriteFrameEnd(ID3D12GraphicsCommandList* commandList)
    {
        if (m_frameId == 0)
            return;

        commandList->EndQuery(m_queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 1);
        commandList->ResolveQueryData(m_queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP,
            0, 2 + GetScopeCount() * 2, m_readback.Get(), 0);
    }

    std::uint16_t DX12GpuTimer::AllocateScope(const char* name, GpuBreakdownCategory category, std::uint16_t parent)
    {
        if (m_frameId == 0)
            return NO_PARENT_SCOPE;

        // 添字だけを原子的に進め、要素は予約したスレッドだけが書く。上限を超えた予約は記録しない
        const auto index = m_scopeCount.fetch_add(1, std::memory_order_relaxed);
        if (index >= m_scopes.size())
            return NO_PARENT_SCOPE;

        // 親は子より先に予約され、発行前に書き終えているため深さを読める
        const auto depth = parent == NO_PARENT_SCOPE ? 0 : m_scopes[parent].depth + 1;
        m_scopes[index] = { name, 0.0, 0.0, parent, static_cast<std::uint16_t>(depth), static_cast<std::uint8_t>(category) };
        return static_cast<std::uint16_t>(index);
    }

    void DX12GpuTimer::WriteTimestamp(ID3D12GraphicsCommandList* commandList, std::uint16_t scope, bool end)
    {
        if (scope != NO_PARENT_SCOPE)
            commandList->EndQuery(m_queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 2 + scope * 2 + (end ? 1 : 0));
    }

    UINT DX12GpuTimer::GetScopeCount() const
    {
        return std::min(m_scopeCount.load(), static_cast<std::uint32_t>(m_scopes.size()));
    }

    void DX12GpuTimer::Submit()
    {
        const auto scopeCount = GetScopeCount();
        const D3D12_RANGE readRange{ 0, (2 + scopeCount * 2) * sizeof(UINT64) };
        void* data = nullptr;
        CheckDX12Result(m_readback->Map(0, &readRange, &data), "Failed to map the timestamp readback buffer.");

        // ticks[0]・ticks[1] はフレーム全体の開始・終了。区間はフレーム開始からの経過時間にする
        const auto* ticks = static_cast<const UINT64*>(data);
        GpuFrameRecord gpu;
        gpu.totalMs = gpu.workMs = static_cast<float>((ticks[1] - ticks[0]) * m_tickMs);

        // Breakdownは最上位の区間だけを集計し、Cascadeなど子の時間を重複させない
        const bool storeScopes = m_mode == ProfileRecordMode::FullHistory;
        if (storeScopes)
            gpu.scopes.reserve(scopeCount);
        for (UINT i = 0; i < scopeCount; ++i)
        {
            auto event = m_scopes[i];
            event.startMs = (ticks[2 + i * 2] - ticks[0]) * m_tickMs;
            event.endMs = (ticks[3 + i * 2] - ticks[0]) * m_tickMs;
            if (event.parentIndex == NO_PARENT_SCOPE)
                gpu.breakdown[event.section] += static_cast<float>(event.endMs - event.startMs);
            if (storeScopes)
                gpu.scopes.push_back(event);
        }
        const D3D12_RANGE writtenRange{ 0, 0 };
        m_readback->Unmap(0, &writtenRange);

        // 最上位の区間で説明できない残りを Others に計上して提出する
        const float knownMs = std::accumulate(gpu.breakdown.begin(), gpu.breakdown.end(), 0.0f);
        gpu.breakdown[static_cast<std::size_t>(GpuBreakdownCategory::Others)] = std::max(0.0f, gpu.totalMs - knownMs);
        Profiler::SubmitGpuFrame(m_frameId, std::move(gpu), m_mode);
    }

    DX12GpuScope::DX12GpuScope(DX12CommandRecorder& recorder, const char* name, GpuBreakdownCategory category,
        std::uint16_t parent)
        : m_timer(recorder.GetFrames().GetGpuTimer()), m_commandList(recorder.GetCommandList()),
          m_scope(m_timer.AllocateScope(name, category, parent))
    {
        m_timer.WriteTimestamp(m_commandList, m_scope, false);
    }
}

#endif
