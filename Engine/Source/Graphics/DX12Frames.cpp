/*=============================================================================

 File   : DX12Frames.cpp
 Desc   : フレームごとの記録資源と定数領域を管理する。

------------------------------------------------------------------------------

 Date   : 2026/11/07
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Profiler/Profiler.h"
#include "Graphics/DX12Frames.h"

#include "Graphics/DX12Device.h"
#include "Log/Logger.h"
#include "D3DX12/d3dx12.h"
#include <algorithm>
#include <cassert>
#include <utility>

namespace Hestia
{
    void DX12Frames::Initialize(DX12Device& device, ID3D12DescriptorHeap* shaderVisibleHeap,
        ID3D12RootSignature* rootSignature)
    {
        m_device = &device;
        m_shaderVisibleHeap = shaderVisibleHeap;
        m_rootSignature = rootSignature;

        // フレームの途中で作るとそのフレームにだけ作成のコストが乗るため、初期化で既定の本数を作る
        for (auto& frame : m_frameContexts)
        {
            for (std::size_t i = 0; i < INITIAL_COMMAND_LIST_COUNT; ++i)
                AddCommandList(frame);
            frame.gpuTimer.Initialize(device.GetDevice(), device.GetTimestampFrequency());
        }
    }

    void DX12Frames::Finalize()
    {
        // Frame が使った Upload ページも GPU 完了後にマップ解除する。
        for (auto& frame : m_frameContexts)
        {
            frame.commandLists.clear();
            frame.usedCommandLists = 0;
            frame.gpuTimer.Finalize();
            frame.fenceValue = 0;
            frame.materialBindings.clear();
            for (auto& page : frame.drawDataPages)
                page.resource->Unmap(0, nullptr);
            frame.drawDataPages.clear();
            frame.drawDataOffset = 0;
        }
        m_frameIndex = 0;
        m_device = nullptr;
        m_shaderVisibleHeap = nullptr;
        m_rootSignature = nullptr;
        m_warnedCommandListGrowth = false;
    }

    void DX12Frames::BeginFrame(const PerFrameConstants& constants)
    {
        // 記録先を次の FrameContext へ進め、前回の利用が終わるまで Allocator や定数を書き換えない
        m_frameIndex = (m_frameIndex + 1) % DX12_FRAME_COUNT;
        auto& frame = Current();
        {
            HE_PROFILE_BREAKDOWN(RenderBreakdownCategory::GPUWait);
            m_device->WaitForFenceValue(frame.fenceValue);
        }

        // Fence が完了したプールと Upload 領域を先頭から再利用する
        frame.usedCommandLists = 0;
        frame.materialBindings.clear();
        frame.drawDataOffset = 0;
        m_frameConstants = UploadDrawData(AsBytes(constants));
    }

    void DX12Frames::EndFrame()
    {
        auto& frame = Current();
        frame.fenceValue = m_device->NextFenceValue();
        CheckDX12Result(m_device->GetQueue()->Signal(m_device->GetFence(), frame.fenceValue),
            "Failed to signal frame fence.");
    }

    void DX12Frames::AddCommandList(FrameContext& frame)
    {
        CommandListEntry entry;
        auto* device = m_device->GetDevice();
        CheckDX12Result(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
            IID_PPV_ARGS(entry.allocator.GetAddressOf())), "Failed to create command allocator.");
        CheckDX12Result(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, entry.allocator.Get(), nullptr,
            IID_PPV_ARGS(entry.commandList.GetAddressOf())), "Failed to create command list.");

        // 借りるときに Reset するため、閉じた状態で置く
        entry.commandList->Close();
        frame.commandLists.push_back(std::move(entry));
    }

    DX12CommandRecorder DX12Frames::BeginRecord()
    {
        // 貸し出しの数とプールの追加だけをロックで守り、Reset と状態の設定はロックの外で行う
        FrameContext& frame = Current();
        ID3D12CommandAllocator* allocator = nullptr;
        ID3D12GraphicsCommandList* commandList = nullptr;
        {
            std::lock_guard lock(m_mutex);
            if (frame.usedCommandLists == frame.commandLists.size())
            {
                // 本数は描画の内容で変わるため止めず、既定値を見直せるよう最初の 1 回だけ知らせる
                if (!std::exchange(m_warnedCommandListGrowth, true))
                    Logger::Warning("The command list pool ran out. Adding command lists during the frame.");
                AddCommandList(frame);
            }

            // 追加でプールの配列が移動しても使えるよう、所有者ではなく COM のポインタを取り出す
            const auto& entry = frame.commandLists[frame.usedCommandLists++];
            allocator = entry.allocator.Get();
            commandList = entry.commandList.Get();
        }

        // 前回の利用は BeginFrame の Fence 待ちで終わっている
        CheckDX12Result(allocator->Reset(), "Failed to reset a frame command allocator.");
        CheckDX12Result(commandList->Reset(allocator, nullptr), "Failed to reset a frame command list.");

        // 各リストは単独で描けるよう、共通ヒープ・Root Signature・フレーム定数を自分で設定する。
        // CS も同じ Root Signature を使う。描画の設定とは別に持たれるので両方へ設定する
        ID3D12DescriptorHeap* heaps[] = { m_shaderVisibleHeap };
        commandList->SetDescriptorHeaps(1, heaps);
        commandList->SetGraphicsRootSignature(m_rootSignature);
        commandList->SetGraphicsRootConstantBufferView(DX12RootParameterIndex::PerFrameCBV, m_frameConstants);
        commandList->SetComputeRootSignature(m_rootSignature);
        commandList->SetComputeRootConstantBufferView(DX12RootParameterIndex::PerFrameCBV, m_frameConstants);
        return DX12CommandRecorder(*this, commandList);
    }

    UploadAllocation DX12Frames::ReserveDrawData(std::size_t alignedSize)
    {
        // CBVとインスタンスSRVで同じフレーム領域を使い、各開始アドレスを256バイトに揃える
        constexpr auto pageSize = DRAW_DATA_PAGE_SIZE;
        assert(alignedSize % 256 == 0 && alignedSize <= pageSize);

        // 位置の決定とページの追加を、記録中の各スレッドの間で排他する
        std::lock_guard lock(m_mutex);
        auto& frame = Current();
        auto offset = frame.drawDataOffset;
        // ページ末尾に収まらない場合は次のページの先頭へ進める
        if (offset % pageSize + alignedSize > pageSize)
            offset += pageSize - offset % pageSize;

        // 記録済みの Draw が参照するページを保持し、足りないときだけ次のページを追加
        if (offset / pageSize == frame.drawDataPages.size())
        {
            FrameContext::DrawDataPage page;
            const CD3DX12_HEAP_PROPERTIES heap(D3D12_HEAP_TYPE_UPLOAD);
            const auto desc = CD3DX12_RESOURCE_DESC::Buffer(pageSize);
            const D3D12_RANGE readRange{ 0, 0 };
            void* mappedData = nullptr;
            CheckDX12Result(m_device->GetDevice()->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(page.resource.GetAddressOf())),
                "Failed to create frame draw data buffer.");
            CheckDX12Result(page.resource->Map(0, &readRange, &mappedData), "Failed to map frame draw data buffer.");
            page.mappedData = static_cast<std::byte*>(mappedData);
            frame.drawDataPages.push_back(std::move(page));
        }

        // 次の予約が上書きしないように進める
        const auto& page = frame.drawDataPages[offset / pageSize];
        frame.drawDataOffset = offset + alignedSize;
        return { page.mappedData + offset % pageSize, page.resource->GetGPUVirtualAddress() + offset % pageSize };
    }

    D3D12_GPU_VIRTUAL_ADDRESS DX12Frames::UploadDrawData(std::span<const std::byte> bytes)
    {
        // 空のデータでも有効なアドレスを返すため、最低 1 バイトを確保し、残りは 0 で埋める
        const auto size = Align256(std::max<std::size_t>(bytes.size(), 1));
        const auto allocation = ReserveDrawData(size);
        auto* end = std::ranges::copy(bytes, allocation.mapped).out;
        std::fill(end, allocation.mapped + size, std::byte{ 0 });
        return allocation.address;
    }

    void DX12Frames::PrepareMaterial(const DXMaterial& material)
    {
        if (material.constantBuffer.size() > D3D12_REQ_CONSTANT_BUFFER_ELEMENT_COUNT * 16u)
        {
            Logger::Error("Material constant buffer exceeds the DX12 limit");
            return;
        }
        Current().materialBindings[&material] = UploadDrawData(material.constantBuffer);
    }

    D3D12_GPU_VIRTUAL_ADDRESS DX12Frames::FindMaterial(const DXMaterial& material) const
    {
        // パスの記録中は表を書き換えないため、複数のジョブから同時に読める
        const auto& bindings = Current().materialBindings;
        const auto binding = bindings.find(&material);
        return binding == bindings.end() ? 0 : binding->second;
    }

#if HESTIA_PROFILER_ENABLED
    std::uint64_t DX12Frames::GetDrawDataUploadBytes() const
    {
        std::uint64_t bytes = 0;
        for (const auto& frame : m_frameContexts)
            bytes += frame.drawDataPages.size() * DRAW_DATA_PAGE_SIZE;
        return bytes;
    }
#endif
}
