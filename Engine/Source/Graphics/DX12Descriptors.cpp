/*=============================================================================

 File   : DX12Descriptors.cpp
 Desc   : Descriptor Heap とビューのスロットを管理する。

------------------------------------------------------------------------------

 Date   : 2026/11/07
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Graphics/DX12Descriptors.h"
#include "Graphics/DX12Support.h"

namespace Hestia
{
    void DX12Descriptors::Initialize(ID3D12Device* device)
    {
        // Descriptor のスロット番号は作成順に割り当て、Backend の終了まで維持する
        CreateHeap(device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, MAX_RTV_COUNT, D3D12_DESCRIPTOR_HEAP_FLAG_NONE,
            "Failed to create RTV descriptor heap.", m_rtv);
        CreateHeap(device, D3D12_DESCRIPTOR_HEAP_TYPE_DSV, MAX_DSV_COUNT, D3D12_DESCRIPTOR_HEAP_FLAG_NONE,
            "Failed to create DSV descriptor heap.", m_dsv);
        CreateHeap(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, MAX_SRV_COUNT, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE,
            "Failed to create shader-visible descriptor heap.", m_srv);
    }

    void DX12Descriptors::Finalize()
    {
        m_rtv = {};
        m_dsv = {};
        m_srv = {};
    }

    void DX12Descriptors::CreateShaderResourceView(ID3D12Device* device, ID3D12Resource* resource, std::uint32_t& index,
        const D3D12_SHADER_RESOURCE_VIEW_DESC* desc)
    {
        device->CreateShaderResourceView(resource, desc, AcquireSlot(m_srv, index, "Exceeded maximum SRV count."));
    }

    void DX12Descriptors::CreateUnorderedAccessView(ID3D12Device* device, ID3D12Resource* resource, std::uint32_t& index,
        const D3D12_UNORDERED_ACCESS_VIEW_DESC* desc)
    {
        device->CreateUnorderedAccessView(resource, nullptr, desc, AcquireSlot(m_srv, index, "Exceeded maximum SRV count."));
    }

    void DX12Descriptors::CreateRenderTargetView(ID3D12Device* device, ID3D12Resource* resource, std::uint32_t& index,
        const D3D12_RENDER_TARGET_VIEW_DESC* desc)
    {
        device->CreateRenderTargetView(resource, desc, AcquireSlot(m_rtv, index, "Exceeded maximum RTV count."));
    }

    void DX12Descriptors::CreateDepthStencilView(ID3D12Device* device, ID3D12Resource* resource, std::uint32_t& index,
        const D3D12_DEPTH_STENCIL_VIEW_DESC* desc)
    {
        device->CreateDepthStencilView(resource, desc, AcquireSlot(m_dsv, index, "Exceeded maximum DSV count."));
    }

    void DX12Descriptors::CreateHeap(ID3D12Device* device, D3D12_DESCRIPTOR_HEAP_TYPE type, uint32_t capacity,
        D3D12_DESCRIPTOR_HEAP_FLAGS flags, std::string_view error, Heap& heap)
    {
        const D3D12_DESCRIPTOR_HEAP_DESC desc{ type, capacity, flags, 0 };
        CheckDX12Result(device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(heap.heap.GetAddressOf())), error);

        heap.start = heap.heap->GetCPUDescriptorHandleForHeapStart();
        heap.increment = device->GetDescriptorHandleIncrementSize(type);
        heap.capacity = capacity;
        heap.next = 0;
    }

    D3D12_CPU_DESCRIPTOR_HANDLE DX12Descriptors::AcquireSlot(Heap& heap, std::uint32_t& index, std::string_view exceeded)
    {
        // 位置は解放しないため、上限は Backend の終了までに作成できる総数になる
        if (index == NO_DESCRIPTOR)
        {
            if (heap.next >= heap.capacity)
                Logger::Fatal(exceeded);
            index = heap.next++;
        }
        return heap.At(index);
    }
}
