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

using namespace Hestia;

bool DX12Descriptors::Initialize(ID3D12Device* device)
{
    // Descriptor のスロット番号は作成順に割り当て、Backend の終了まで維持する。
    HRESULT hr;
    // 各DescriptorHeapのインクリメントサイズを取得
    m_rtvIncrementSize = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    m_dsvIncrementSize = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
    m_srvIncrementSize = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

    // RTVHeapの作成
    D3D12_DESCRIPTOR_HEAP_DESC heapDesc{};
    heapDesc.NumDescriptors = MAX_RTV_COUNT;
    heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    heapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;

    hr = device->CreateDescriptorHeap(
        &heapDesc, IID_PPV_ARGS(m_rtvHeap.GetAddressOf()));
    if (!CheckDX12Result(hr, L"Failed to create RTV descriptor heap.")) return false;

    // RTVHeapの先頭ハンドルを取得
    m_rtvHeapStart = m_rtvHeap->GetCPUDescriptorHandleForHeapStart();


    // DSVHeapの作成
    heapDesc.NumDescriptors = MAX_DSV_COUNT;
    heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    heapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;

    hr = device->CreateDescriptorHeap(
        &heapDesc, IID_PPV_ARGS(m_dsvHeap.GetAddressOf()));
    if (!CheckDX12Result(hr, L"Failed to create DSV descriptor heap.")) return false;

    // DSVHeapの先頭ハンドルを取得
    m_dsvHeapStart = m_dsvHeap->GetCPUDescriptorHandleForHeapStart();


    // 常駐ヒープの各スロットへ直接 SRV を作成する
    heapDesc.NumDescriptors = MAX_SRV_COUNT;
    heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    heapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;

    hr = device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(m_srvHeap.GetAddressOf()));
    if (!CheckDX12Result(hr, L"Failed to create shader-visible descriptor heap."))
        return false;

    m_srvHeapStart = m_srvHeap->GetCPUDescriptorHandleForHeapStart();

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
    m_rtvHeap.Reset();
    m_dsvHeap.Reset();
    m_srvHeap.Reset();
    m_rtvHeapIndex = m_dsvHeapIndex = 0;
    m_nextSrvIndex = 0;
    m_nullShadowMapIndex = UINT32_MAX;
    m_rtvIncrementSize = m_dsvIncrementSize = m_srvIncrementSize = 0;
}

bool DX12Descriptors::CreateShaderResourceView(ID3D12Device* device, ID3D12Resource* resource,
    uint32_t& srvHeapIndex, D3D12_SHADER_RESOURCE_VIEW_DESC* srvDesc)
{
    if (!device || (!resource && !srvDesc) || !m_srvHeap)
        return false;

    if (m_nextSrvIndex >= MAX_SRV_COUNT)
    {
        MessageBox(nullptr, L"Exceeded maximum SRV count.", L"Error", MB_OK);
        return false;
    }

    // 未使用のスロットへ書き込み、GPU が参照する既存の Descriptor を保持する
    auto handle = m_srvHeapStart;
    handle.ptr += static_cast<SIZE_T>(m_srvIncrementSize) * m_nextSrvIndex;
    device->CreateShaderResourceView(resource, srvDesc, handle);
    srvHeapIndex = m_nextSrvIndex++;
    return true;
}

bool DX12Descriptors::CreateRenderTargetView(ID3D12Device* device,
    ID3D12Resource* resource,
    int& rtvHeapIndex,
    D3D12_RENDER_TARGET_VIEW_DESC* rtvDesc)
{
    if(m_rtvHeapIndex >= MAX_RTV_COUNT)
    {
        MessageBox(nullptr, L"Exceeded maximum RTV count.", L"Error", MB_OK);
        return false;
    }

    // RTVの作成
    D3D12_CPU_DESCRIPTOR_HANDLE handle = m_rtvHeapStart;
    handle.ptr += m_rtvIncrementSize * m_rtvHeapIndex;
    device->CreateRenderTargetView(
        resource,
        rtvDesc,
        handle);

    // RTVヒープのインデックスを返す
    rtvHeapIndex = m_rtvHeapIndex;

    // RTVヒープのインデックスを更新
    m_rtvHeapIndex++;
    return true;
}

bool DX12Descriptors::CreateDepthStencilView(ID3D12Device* device,
    ID3D12Resource* resource,
    int& dsvHeapIndex,
    D3D12_DEPTH_STENCIL_VIEW_DESC* dsvDesc)
{
    if(m_dsvHeapIndex >= MAX_DSV_COUNT)
    {
        MessageBox(nullptr, L"Exceeded maximum DSV count.", L"Error", MB_OK);
        return false;
    }

    // DSVの作成
    D3D12_CPU_DESCRIPTOR_HANDLE handle = m_dsvHeapStart;
    handle.ptr += m_dsvIncrementSize * m_dsvHeapIndex;
    device->CreateDepthStencilView(
        resource,
        dsvDesc,
        handle);

    // DSVヒープのインデックスを返す
    dsvHeapIndex = m_dsvHeapIndex;

    // DSVヒープのインデックスを更新
    m_dsvHeapIndex++;
    return true;
}
