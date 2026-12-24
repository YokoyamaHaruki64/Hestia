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

#include <utility>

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

        // 影が無効な全ビューで同じ Texture2DArray<float> の null SRV を共有する
        D3D12_SHADER_RESOURCE_VIEW_DESC nullShadowMap{};
        nullShadowMap.Format = DX12_SHADOW_SRV_FORMAT;
        nullShadowMap.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
        nullShadowMap.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        nullShadowMap.Texture2DArray.MipLevels = 1;
        nullShadowMap.Texture2DArray.ArraySize = 4;
        CreateShaderResourceView(device, nullptr, m_nullShadowMapIndex, &nullShadowMap);
    }

    void DX12Descriptors::Finalize()
    {
        m_rtv = {};
        m_dsv = {};
        m_srv = {};
        m_nullShadowMapIndex = UINT32_MAX;
    }

    void DX12Descriptors::CreateShaderResourceView(ID3D12Device* device, ID3D12Resource* resource,
        uint32_t& index, D3D12_SHADER_RESOURCE_VIEW_DESC* desc)
    {
        assert(device && (resource || desc) && m_srv.heap);

        // 未使用のスロットへ書き込み、GPU が参照する既存の Descriptor を保持する
        int slot = -1;
        AcquireSlot(m_srv, slot, "Exceeded maximum SRV count.");
        device->CreateShaderResourceView(resource, desc, m_srv.At(static_cast<uint32_t>(slot)));
        index = static_cast<uint32_t>(slot);
    }

    std::uint32_t DX12Descriptors::AllocateRange(std::uint32_t count)
    {
        // 番号の計算だけで引けるよう、必ず連続した場所を渡す
        if (count > m_srv.capacity - m_srv.next)
            Logger::Fatal("Exceeded maximum SRV count.");
        return std::exchange(m_srv.next, m_srv.next + count);
    }

    void DX12Descriptors::WriteShaderResourceView(ID3D12Device* device, ID3D12Resource* resource, std::uint32_t index,
        const D3D12_SHADER_RESOURCE_VIEW_DESC& desc)
    {
        device->CreateShaderResourceView(resource, &desc, m_srv.At(index));
    }

    void DX12Descriptors::WriteUnorderedAccessView(ID3D12Device* device, ID3D12Resource* resource, std::uint32_t index,
        const D3D12_UNORDERED_ACCESS_VIEW_DESC& desc)
    {
        device->CreateUnorderedAccessView(resource, nullptr, &desc, m_srv.At(index));
    }

    void DX12Descriptors::CreateRenderTargetView(ID3D12Device* device, ID3D12Resource* resource, int& index,
        const D3D12_RENDER_TARGET_VIEW_DESC* desc)
    {
        AcquireSlot(m_rtv, index, "Exceeded maximum RTV count.");
        device->CreateRenderTargetView(resource, desc, GetRTVHandle(index));
    }

    void DX12Descriptors::CreateDepthStencilView(ID3D12Device* device, ID3D12Resource* resource, int& index,
        D3D12_DEPTH_STENCIL_VIEW_DESC* desc)
    {
        AcquireSlot(m_dsv, index, "Exceeded maximum DSV count.");
        device->CreateDepthStencilView(resource, desc, GetDSVHandle(index));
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

    void DX12Descriptors::AcquireSlot(Heap& heap, int& index, std::string_view exceeded)
    {
        if (index >= 0)
            return;

        // スロットは解放しないため、上限は Backend の終了までに作成できる総数になる。上限は固定の設計値のため超えたら終了する
        if (heap.next >= heap.capacity)
            Logger::Fatal(exceeded);

        index = static_cast<int>(heap.next++);
    }
}
