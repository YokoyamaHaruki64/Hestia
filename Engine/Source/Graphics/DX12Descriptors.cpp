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
    bool DX12Descriptors::Initialize(ID3D12Device* device)
    {
        // Descriptor のスロット番号は作成順に割り当て、Backend の終了まで維持する
        if (!CreateHeap(device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, MAX_RTV_COUNT, D3D12_DESCRIPTOR_HEAP_FLAG_NONE,
                L"Failed to create RTV descriptor heap.", m_rtv) ||
            !CreateHeap(device, D3D12_DESCRIPTOR_HEAP_TYPE_DSV, MAX_DSV_COUNT, D3D12_DESCRIPTOR_HEAP_FLAG_NONE,
                L"Failed to create DSV descriptor heap.", m_dsv) ||
            !CreateHeap(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, MAX_SRV_COUNT, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE,
                L"Failed to create shader-visible descriptor heap.", m_srv))
            return false;

        // 影が無効な全ビューで同じ Texture2DArray<float> の null SRV を共有する
        D3D12_SHADER_RESOURCE_VIEW_DESC nullShadowMap{};
        nullShadowMap.Format = DX12_SHADOW_SRV_FORMAT;
        nullShadowMap.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
        nullShadowMap.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        nullShadowMap.Texture2DArray.MipLevels = 1;
        nullShadowMap.Texture2DArray.ArraySize = 4;
        return CreateShaderResourceView(device, nullptr, m_nullShadowMapIndex, &nullShadowMap);
    }

    void DX12Descriptors::Finalize()
    {
        m_rtv = {};
        m_dsv = {};
        m_srv = {};
        m_nullShadowMapIndex = UINT32_MAX;
    }

    bool DX12Descriptors::CreateShaderResourceView(ID3D12Device* device, ID3D12Resource* resource,
        uint32_t& index, D3D12_SHADER_RESOURCE_VIEW_DESC* desc)
    {
        if (!device || (!resource && !desc) || !m_srv.heap)
            return false;

        // 未使用のスロットへ書き込み、GPU が参照する既存の Descriptor を保持する
        int slot = -1;
        if (!AcquireSlot(m_srv, slot, L"Exceeded maximum SRV count."))
            return false;

        device->CreateShaderResourceView(resource, desc, m_srv.At(static_cast<uint32_t>(slot)));
        index = static_cast<uint32_t>(slot);
        return true;
    }

    bool DX12Descriptors::CreateRenderTargetView(ID3D12Device* device, ID3D12Resource* resource, int& index)
    {
        if (!AcquireSlot(m_rtv, index, L"Exceeded maximum RTV count."))
            return false;

        device->CreateRenderTargetView(resource, nullptr, GetRTVHandle(index));
        return true;
    }

    bool DX12Descriptors::CreateDepthStencilView(ID3D12Device* device, ID3D12Resource* resource, int& index,
        D3D12_DEPTH_STENCIL_VIEW_DESC* desc)
    {
        if (!AcquireSlot(m_dsv, index, L"Exceeded maximum DSV count."))
            return false;

        device->CreateDepthStencilView(resource, desc, GetDSVHandle(index));
        return true;
    }

    bool DX12Descriptors::CreateHeap(ID3D12Device* device, D3D12_DESCRIPTOR_HEAP_TYPE type, uint32_t capacity,
        D3D12_DESCRIPTOR_HEAP_FLAGS flags, const wchar_t* error, Heap& heap)
    {
        const D3D12_DESCRIPTOR_HEAP_DESC desc{ type, capacity, flags, 0 };
        if (!CheckDX12Result(device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(heap.heap.GetAddressOf())), error))
            return false;

        heap.start = heap.heap->GetCPUDescriptorHandleForHeapStart();
        heap.increment = device->GetDescriptorHandleIncrementSize(type);
        heap.capacity = capacity;
        heap.next = 0;
        return true;
    }

    bool DX12Descriptors::AcquireSlot(Heap& heap, int& index, const wchar_t* exceeded)
    {
        if (index >= 0)
            return true;

        // スロットは解放しないため、上限は Backend の終了までに作成できる総数になる
        if (heap.next >= heap.capacity)
        {
            MessageBox(nullptr, exceeded, L"Error", MB_OK);
            return false;
        }

        index = static_cast<int>(heap.next++);
        return true;
    }
}
