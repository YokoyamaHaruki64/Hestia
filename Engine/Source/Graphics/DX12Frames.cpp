/*=============================================================================

 File   : DX12Frames.cpp
 Desc   : フレーム記録の開始、送信、定数領域を管理する。

------------------------------------------------------------------------------

 Date   : 2026/11/07
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Graphics/DX12Frames.h"

#include "Graphics/DX12Device.h"
#include "Graphics/DX12Descriptors.h"
#include "Graphics/DX12Presentation.h"
#include "Graphics/DX12Pipelines.h"
#include "Graphics/DX12Resources.h"
#include "Graphics/OverlayHook.h"
#include "Asset/Material.h"
#include "Asset/MaterialShader.h"
#include "Log/Logger.h"
#include "D3DX12/d3dx12.h"
#include <chrono>
#include <cstring>

using namespace Hestia;

namespace
{
    constexpr UINT Align256(UINT size) { return (size + 255) & ~255u; }
    constexpr UINT FRAME_CONSTANTS_SIZE = Align256(sizeof(PerFrameConstants));
}

bool DX12Frames::CreateVisibleHeaps(ID3D12Device* device, const DX12Descriptors& descriptors)
{
    for (auto& frame : m_FrameContexts)
    {
        if (!descriptors.CreateVisibleHeap(device, frame.srvVisibleHeap))
            return false;
    }
    return true;
}

bool DX12Frames::CreateCommandLists(ID3D12Device* device)
{
    HRESULT hr;
    // CommandAllocatorとCommandListの作成
    for (int i = 0; i < DX12_FRAME_COUNT; ++i)
    {
        hr = device->CreateCommandAllocator(
            D3D12_COMMAND_LIST_TYPE_DIRECT,
            IID_PPV_ARGS(m_FrameContexts[i].commandAllocator.GetAddressOf()));

        if (!CheckDX12Result(hr, L"Failed to create command allocator.")) return false;

        // CommandListの作成
        hr = device->CreateCommandList(
            0,
            D3D12_COMMAND_LIST_TYPE_DIRECT,
            m_FrameContexts[i].commandAllocator.Get(),
            nullptr,
            IID_PPV_ARGS(m_FrameContexts[i].commandList.GetAddressOf()));

        if (!CheckDX12Result(hr, L"Failed to create command list.")) return false;

        // CommandListを閉じる
        m_FrameContexts[i].commandList->Close();
    }

    return true;
}

bool DX12Frames::CreateConstants(ID3D12Device* device)
{
    HRESULT hr;
    // ConstantBufferの作成
    D3D12_HEAP_PROPERTIES heapProperties{};
    heapProperties.Type = D3D12_HEAP_TYPE_UPLOAD;	// GPUからの読み取りは遅いため最適化の場合Defaultにする(Defaultの場合はUploadHeapからCopyする必要がある)

    D3D12_RESOURCE_DESC cbDesc{};
    cbDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    cbDesc.Alignment = 0;
    cbDesc.Height = 1;
    cbDesc.DepthOrArraySize = 1;
    cbDesc.MipLevels = 1;
    cbDesc.Format = DXGI_FORMAT_UNKNOWN;
    cbDesc.SampleDesc.Count = 1;
    cbDesc.SampleDesc.Quality = 0;
    cbDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

    // 全ビューで共有するフレーム定数を確保する
    cbDesc.Width = FRAME_CONSTANTS_SIZE;
    for( int i = 0; i < DX12_FRAME_COUNT; ++i)
    {
        hr = device->CreateCommittedResource(
            &heapProperties,
            D3D12_HEAP_FLAG_NONE,
            &cbDesc,
            D3D12_RESOURCE_STATE_GENERIC_READ,
            nullptr,
            IID_PPV_ARGS(m_FrameContexts[i].perFrameCB.GetAddressOf()));

        if (!CheckDX12Result(hr, L"Failed to create PerFrame ConstantBuffer.")) return false;
    }

    return true;
}

bool DX12Frames::BeginDraw(DX12Device& device, const DX12Pipelines& pipelines, bool hasViews,
    float totalTime, RenderTimings* timings)
{
    m_frameIndex = (m_frameIndex + 1) % DX12_FRAME_COUNT;
    FrameContext& frame = m_FrameContexts[m_frameIndex];
    ID3D12GraphicsCommandList* cmd = frame.commandList.Get();

    // この Frame の前回の利用が終わるまで、Allocator や定数を書き換えない。
    if (frame.fenceValue != 0 && device.GetFence()->GetCompletedValue() < frame.fenceValue)
    {
        const auto waitStart = std::chrono::steady_clock::now();
        if (FAILED(device.GetFence()->SetEventOnCompletion(frame.fenceValue, device.GetFenceEvent())) ||
            WaitForSingleObject(device.GetFenceEvent(), INFINITE) != WAIT_OBJECT_0)
            return false;
        if (timings)
            timings->m_gpuWaitMs += std::chrono::duration<float, std::milli>(
                std::chrono::steady_clock::now() - waitStart).count();
    }

    // PSO は描画する Pass ごとに設定するため、描画開始時は指定しない。
    if (FAILED(frame.commandAllocator->Reset()) ||
        FAILED(frame.commandList->Reset(frame.commandAllocator.Get(), nullptr)))
        return false;

    // 3D ビューがなければ UI だけを記録する
    if (!hasViews)
        return true;

    // VisibleSRVHeapの設定
    ID3D12DescriptorHeap* heaps[] = { frame.srvVisibleHeap.Get() };
    cmd->SetDescriptorHeaps(1, heaps);

    // RootSignatureの設定
    cmd->SetGraphicsRootSignature(pipelines.GetRootSignature());

    // Fence が完了した領域へ全ビュー共通の時刻を書き込む
    void* pData;
    if (FAILED(frame.perFrameCB->Map(0, nullptr, &pData)))
    {
        frame.commandList->Close();
        return false;
    }

    const PerFrameConstants perFrame{ totalTime };
    std::memcpy(pData, &perFrame, sizeof(perFrame));
    frame.perFrameCB->Unmap(0, nullptr);

    cmd->SetGraphicsRootConstantBufferView(static_cast<UINT>(DX12RootParameterIndex::PerFrameCBV),
        frame.perFrameCB->GetGPUVirtualAddress());

    // Fence完了済みのHeapとUpload領域を再利用し、今フレームのMaterialを再取得する
    frame.m_materialBindings.clear();
    frame.m_uiTextureBindings.clear();
    frame.visibleSRVCount = 0;
    frame.drawDataOffset = 0;
    return true;
}

void DX12Frames::BindCamera(D3D12_GPU_VIRTUAL_ADDRESS address)
{
    GetCommandList()->SetGraphicsRootConstantBufferView(static_cast<UINT>(DX12RootParameterIndex::CameraCBV), address);
}

void DX12Frames::BindLight(D3D12_GPU_VIRTUAL_ADDRESS address)
{
    GetCommandList()->SetGraphicsRootConstantBufferView(static_cast<UINT>(DX12RootParameterIndex::LightCBV), address);
}

void DX12Frames::BindShadowMap(ID3D12Device* device, const DX12Descriptors& descriptors,
    std::size_t viewIndex, UINT srvIndex)
{
    if (viewIndex >= DX12_MAX_VIEW_SHADOW_SRV_COUNT)
        return;

    // 同じフレーム内で他のビューが記録済みの Descriptor を上書きしない
    auto& frame = Current();
    const UINT slot = DX12_SYSTEM_TEXTURE_COUNT + DX12_MAX_MATERIAL_COUNT * MAX_MATERIAL_TEXTURE +
        DX12_MAX_UI_TEXTURE_COUNT + static_cast<UINT>(viewIndex);
    const auto offset = static_cast<SIZE_T>(descriptors.GetSRVIncrementSize()) * slot;
    auto destination = frame.srvVisibleHeap->GetCPUDescriptorHandleForHeapStart();
    destination.ptr += offset;

    // 影が無効なビューも Shader と同じ型の null SRV をバインドする
    if (srvIndex != UINT32_MAX)
    {
        device->CopyDescriptorsSimple(1, destination, descriptors.GetSRVHandle(srvIndex),
            D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    }
    else
    {
        D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format = DX12_SHADOW_SRV_FORMAT;
        srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Texture2DArray.MipLevels = 1;
        srv.Texture2DArray.ArraySize = 4;
        device->CreateShaderResourceView(nullptr, &srv, destination);
    }

    auto gpuHandle = frame.srvVisibleHeap->GetGPUDescriptorHandleForHeapStart();
    gpuHandle.ptr += offset;
    GetCommandList()->SetGraphicsRootDescriptorTable(static_cast<UINT>(DX12RootParameterIndex::ShadowMapSRV), gpuHandle);
}

void DX12Frames::DrawMesh(const DX12Resources& resources, const DXMesh& mesh, const SubMesh& range,
    PrimitiveTopologyType topology, std::span<const VertexStream> streams, UINT instanceCount)
{
    // Mesh に必要な Stream がない場合は共通バッファで補う
    std::array<D3D12_VERTEX_BUFFER_VIEW, static_cast<std::size_t>(VertexStream::Count)> views{};
    for (const auto stream : streams)
        views[static_cast<std::size_t>(stream)] = resources.GetVertexBuffer(mesh, stream).m_view;

    // Shader Pass のトポロジで SubMesh の範囲を描画する
    auto primitive = D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
    if (topology == PrimitiveTopologyType::Line)
        primitive = D3D_PRIMITIVE_TOPOLOGY_LINELIST;
    else if (topology == PrimitiveTopologyType::Point)
        primitive = D3D_PRIMITIVE_TOPOLOGY_POINTLIST;

    auto* commandList = GetCommandList();
    commandList->IASetPrimitiveTopology(primitive);
    commandList->IASetVertexBuffers(0, static_cast<UINT>(views.size()), views.data());
    commandList->IASetIndexBuffer(&mesh.m_indexView);
    commandList->DrawIndexedInstanced(range.m_indexCount, instanceCount, range.m_firstIndex, 0, 0);
}

bool DX12Frames::BindSystemTexture(ID3D12Device* device, const DX12Resources& resources,
    const DX12Descriptors& descriptors, AssetHandle<Texture> handle)
{
    auto& frame = Current();
    const auto& fallback = resources.BlackTexture();
    if (!device || !frame.srvVisibleHeap || !fallback.m_resource ||
        fallback.m_masterSRVIndex == UINT32_MAX)
        return false;

    // 解決に失敗した Texture は黒へ置き換え、同じ固定長の System table を使う
    const auto* texture = resources.GetTexture(handle);
    const UINT textureIndex = texture ? texture->m_masterSRVIndex : fallback.m_masterSRVIndex;
    if (textureIndex == UINT32_MAX)
        return false;

    const UINT increment = descriptors.GetSRVIncrementSize();
    auto destination = frame.srvVisibleHeap->GetCPUDescriptorHandleForHeapStart();
    for (UINT slot = 0; slot < DX12_SYSTEM_TEXTURE_COUNT; ++slot)
    {
        const UINT sourceIndex = slot == 0 ? textureIndex : fallback.m_masterSRVIndex;
        device->CopyDescriptorsSimple(1, destination, descriptors.GetSRVHandle(sourceIndex),
            D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        destination.ptr += increment;
    }

    auto gpuHandle = frame.srvVisibleHeap->GetGPUDescriptorHandleForHeapStart();
    frame.commandList->SetGraphicsRootDescriptorTable(
        static_cast<UINT>(DX12RootParameterIndex::PerSystemSRV), gpuHandle);
    return true;
}

bool DX12Frames::EndDraw(DX12Device& device, DX12Presentation& presentation,
    const DX12Descriptors& descriptors, bool presentMain, DXRenderTarget* presentTarget,
    std::span<DXRenderTarget* const> drawnTargets, std::span<IOverlayHook* const> overlayHooks,
    std::size_t slotIndex, RenderTimings* timings)
{
    ID3D12GraphicsCommandList* commandList = m_FrameContexts[m_frameIndex].commandList.Get();
    const bool hasHooks = !overlayHooks.empty();

    // 出力先ターゲットとオーバーレイフックの組み合わせに応じて BackBuffer を準備する
    if (hasHooks)
    {
        presentation.TransitionTargetsForOverlay(commandList, drawnTargets);
        D3D12_CPU_DESCRIPTOR_HANDLE backBufferRtv{};
        if (presentMain)
        {
            if (presentTarget)
            {
                presentation.RecordBackBufferCopy(commandList, descriptors, *presentTarget, true);
                backBufferRtv = presentation.GetCurrentBackBufferRtv(descriptors);
            }
            else
                backBufferRtv = presentation.PrepareBackBufferForOverlay(commandList, descriptors, true);
        }

        const OverlayContext context{
            device.GetDevice(),
            presentMain ? commandList : nullptr,
            backBufferRtv,
            slotIndex,
            &presentation
        };
        const auto overlayStart = std::chrono::steady_clock::now();
        for (auto* hook : overlayHooks)
            hook->RecordMain(context);
        if (timings)
            timings->m_overlayRenderMs += std::chrono::duration<float, std::milli>(
                std::chrono::steady_clock::now() - overlayStart).count();

        if (presentMain)
            presentation.EndOverlayDraw(commandList);
    }
    else if (presentMain && presentTarget)
        presentation.RecordBackBufferCopy(commandList, descriptors, *presentTarget, false);

    // 失敗したコマンドリストを送らず、次フレームの記録も停止する
    if (!CheckDX12Result(commandList->Close(), L"Failed to close frame command list."))
        return false;

    {
        const auto executeStart = std::chrono::steady_clock::now();
        ID3D12CommandList* commandLists[] = { commandList };
        device.GetQueue()->ExecuteCommandLists(_countof(commandLists), commandLists);
        if (timings)
            timings->m_drawCpuMs += std::chrono::duration<float, std::milli>(
                std::chrono::steady_clock::now() - executeStart).count();
    }

    // 同じフレームの外部出力処理も、完了を示す Signal より前に実行する
    if (hasHooks)
    {
        const auto postStart = std::chrono::steady_clock::now();
        for (auto* hook : overlayHooks)
            hook->PostExecute();
        if (timings)
            timings->m_overlayRenderMs += std::chrono::duration<float, std::milli>(
                std::chrono::steady_clock::now() - postStart).count();
    }

    // シグナルの送信
    const UINT64 fenceValue = device.NextFenceValue();
    if (!CheckDX12Result(device.GetQueue()->Signal(device.GetFence(), fenceValue), L"Failed to signal frame fence."))
        return false;
    m_FrameContexts[m_frameIndex].fenceValue = device.LastFenceValue();

    if (presentMain && (presentTarget || hasHooks))
        presentation.Present();

    return true;
}

D3D12_GPU_VIRTUAL_ADDRESS DX12Frames::UploadDrawData(ID3D12Device* device, std::span<const std::byte> bytes)
{
    // CBVとインスタンスSRVで同じフレーム領域を使い、各開始アドレスを256バイトに揃える
    constexpr std::size_t pageSize = 1u << 20;
    if (bytes.size() > pageSize)
        return 0;

    const auto size = Align256(static_cast<UINT>(std::max<std::size_t>(bytes.size(), 1)));
    auto& frame = m_FrameContexts[m_frameIndex];
    auto offset = frame.drawDataOffset;
    if (offset % pageSize + size > pageSize)
        offset += pageSize - offset % pageSize;

    // 記録済みの Draw が参照するページを保持し、足りないときだけ次のページを追加
    if (offset / pageSize == frame.drawDataPages.size())
    {
        FrameContext::DrawDataPage page;
        const CD3DX12_HEAP_PROPERTIES heap(D3D12_HEAP_TYPE_UPLOAD);
        const auto desc = CD3DX12_RESOURCE_DESC::Buffer(pageSize);
        const D3D12_RANGE readRange{ 0, 0 };
        void* mappedData = nullptr;
        const HRESULT createResult = device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
            D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(page.resource.GetAddressOf()));
        if (!CheckDX12Result(createResult, L"Failed to create frame draw data buffer."))
            return 0;

        const HRESULT mapResult = page.resource->Map(0, &readRange, &mappedData);
        if (!CheckDX12Result(mapResult, L"Failed to map frame draw data buffer."))
            return 0;
        page.mappedData = static_cast<std::byte*>(mappedData);
        frame.drawDataPages.push_back(std::move(page));
    }

    // CPU 側のパック済みデータを転送し、次の Draw が上書きしないように進める
    const auto& page = frame.drawDataPages[offset / pageSize];
    auto* destination = page.mappedData + offset % pageSize;
    if (!bytes.empty())
        std::memcpy(destination, bytes.data(), bytes.size());
    std::memset(destination + bytes.size(), 0, size - bytes.size());
    frame.drawDataOffset = offset + size;
    return page.resource->GetGPUVirtualAddress() + offset % pageSize;
}

void DX12Frames::Finalize()
{
    // Frame が使った Upload ページも GPU 完了後にマップ解除する。
    for (auto& frame : m_FrameContexts)
    {
        frame.commandList.Reset();
        frame.commandAllocator.Reset();
        frame.perFrameCB.Reset();
        frame.srvVisibleHeap.Reset();
        frame.fenceValue = 0;
        frame.visibleSRVCount = 0;
        frame.m_materialBindings.clear();
        frame.m_uiTextureBindings.clear();
        for (auto& page : frame.drawDataPages)
            page.resource->Unmap(0, nullptr);
        frame.drawDataPages.clear();
        frame.drawDataOffset = 0;
    }
    m_frameIndex = 0;
}

bool DX12Frames::BindMaterial(ID3D12Device* device, const DX12Resources& resources,
    const DX12Descriptors& descriptors, const Material& material)
{
    // 既に記録したMaterialはHeapが満杯になった後も同じ領域を使える
    auto& frame = Current();
    auto binding = frame.m_materialBindings.find(&material);
    if (binding == frame.m_materialBindings.end())
    {
        if (frame.visibleSRVCount >= DX12_MAX_MATERIAL_COUNT)
            return false;

        // このフレームでの初回利用時にMaterial定数を確保する
        const auto bytes = material.GetConstantBuffer();
        if (bytes.size() > D3D12_REQ_CONSTANT_BUFFER_ELEMENT_COUNT * 16u)
        {
            Logger::Error("Material constant buffer exceeds the DX12 limit");
            return false;
        }
        const auto address = UploadDrawData(device, bytes);
        if (address == 0)
            return false;

        // ReflectionのスロットにTextureを割り当て、空きは白Textureで埋める
        std::array<int, MAX_MATERIAL_TEXTURE> slots;
        slots.fill(static_cast<int>(resources.WhiteTexture().m_masterSRVIndex));
        for (const auto& property : material.GetShader()->GetProperties())
        {
            if (property.m_resourceSlot >= MAX_MATERIAL_TEXTURE)
                continue;
            if (const auto* texture = resources.GetTexture(material.GetTexture(property.m_name)))
                slots[property.m_resourceSlot] = static_cast<int>(texture->m_masterSRVIndex);
        }
        const auto textures = CopyMaterialTextures(device, descriptors, slots);
        binding = frame.m_materialBindings.emplace(&material, MaterialBinding{ address, textures }).first;
    }

    // System Textureは専用領域を用意するまで同じテーブルを参照する
    const auto& data = binding->second;
    frame.commandList->SetGraphicsRootConstantBufferView(
        static_cast<UINT>(DX12RootParameterIndex::PerMaterialCBV), data.m_constants);
    frame.commandList->SetGraphicsRootDescriptorTable(
        static_cast<UINT>(DX12RootParameterIndex::PerMaterialSRV), data.m_textures);
    return true;
}

bool DX12Frames::BindMainImage(ID3D12Device* device, const DX12Resources& resources,
    const DX12Descriptors& descriptors, AssetHandle<Texture> handle)
{
    auto& frame = Current();
    const auto* texture = resources.GetTexture(handle);
    const uint32_t srvIndex = texture ? texture->m_masterSRVIndex : resources.WhiteTexture().m_masterSRVIndex;
    auto binding = frame.m_uiTextureBindings.find(srvIndex);
    if (binding == frame.m_uiTextureBindings.end())
    {
        // Material 用固定領域の後ろへ、SRV ごとに一度だけ UI descriptor を複製
        if (frame.m_uiTextureBindings.size() >= DX12_MAX_UI_TEXTURE_COUNT)
            return false;

        const UINT increment = descriptors.GetSRVIncrementSize();
        const UINT slot = DX12_SYSTEM_TEXTURE_COUNT + DX12_MAX_MATERIAL_COUNT * MAX_MATERIAL_TEXTURE +
            static_cast<UINT>(frame.m_uiTextureBindings.size());
        auto destination = frame.srvVisibleHeap->GetCPUDescriptorHandleForHeapStart();
        destination.ptr += static_cast<SIZE_T>(increment) * slot;
        device->CopyDescriptorsSimple(1, destination, descriptors.GetSRVHandle(srvIndex),
            D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

        auto gpuHandle = frame.srvVisibleHeap->GetGPUDescriptorHandleForHeapStart();
        gpuHandle.ptr += static_cast<UINT64>(increment) * slot;
        binding = frame.m_uiTextureBindings.emplace(srvIndex, gpuHandle).first;
    }

    frame.commandList->SetGraphicsRootDescriptorTable(
        static_cast<UINT>(DX12RootParameterIndex::UITextureSRV), binding->second);
    return true;
}

D3D12_GPU_DESCRIPTOR_HANDLE DX12Frames::CopyMaterialTextures(ID3D12Device* device, const DX12Descriptors& descriptors,
    const std::array<int, MAX_MATERIAL_TEXTURE>& slots)
{
    // 前の Draw が読むテーブルを残し、現在の Frame の空き範囲へコピーする。
    auto& frame = Current();
    const UINT increment = descriptors.GetSRVIncrementSize();
    const UINT offset = increment * (DX12_SYSTEM_TEXTURE_COUNT +
        frame.visibleSRVCount * MAX_MATERIAL_TEXTURE);
    auto destination = frame.srvVisibleHeap->GetCPUDescriptorHandleForHeapStart();
    destination.ptr += offset;

    for (const auto slot : slots)
    {
        device->CopyDescriptorsSimple(1, destination, descriptors.GetSRVHandle(slot),
            D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        destination.ptr += increment;
    }

    // 後続のDrawからも参照できるようテーブルの先頭を返す
    auto gpuHandle = frame.srvVisibleHeap->GetGPUDescriptorHandleForHeapStart();
    gpuHandle.ptr += offset;
    ++frame.visibleSRVCount;
    return gpuHandle;
}
