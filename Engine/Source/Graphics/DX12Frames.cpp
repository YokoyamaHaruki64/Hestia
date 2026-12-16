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
#include "Graphics/IRenderPass.h"
#include "Graphics/RenderWorld.h"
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

bool DX12Frames::BeginDraw(DX12Device& device, const DX12Pipelines& pipelines,
    const DX12Descriptors& descriptors, bool hasViews, const PerFrameConstants& constants, RenderTimings* timings)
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

    // ビューがなければ Present とオーバーレイだけを記録する
    if (!hasViews)
        return true;

    // Bindless の Root Signature を設定する前に共通ヒープをバインドする
    ID3D12DescriptorHeap* heaps[] = { descriptors.GetShaderVisibleHeap() };
    cmd->SetDescriptorHeaps(1, heaps);
    cmd->SetGraphicsRootSignature(pipelines.GetRootSignature());

    // Fence が完了した領域へ全ビュー共通の定数を書き込む
    void* pData;
    if (FAILED(frame.perFrameCB->Map(0, nullptr, &pData)))
    {
        frame.commandList->Close();
        return false;
    }

    std::memcpy(pData, &constants, sizeof(constants));
    frame.perFrameCB->Unmap(0, nullptr);

    cmd->SetGraphicsRootConstantBufferView(static_cast<UINT>(DX12RootParameterIndex::PerFrameCBV),
        frame.perFrameCB->GetGPUVirtualAddress());

    // 今フレームの Material 定数を転送するため Upload 領域を再利用する
    frame.m_materialBindings.clear();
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

bool DX12Frames::BindInstances(ID3D12Device* device, const InstanceLayout& layout,
    std::span<const DrawCommand> commands, std::span<const RenderItem> items, std::span<const Matrix4x4_SIMD> worldMatrices)
{
    const auto stride = layout.m_stride;
    if (commands.empty() || stride == 0 || commands.size() > DRAW_DATA_PAGE_SIZE / stride)
        return false;

    // 一時バッファを介さず Upload ページへ直接書き込み、0 埋めと二重コピーを省く
    const auto allocation = AllocateDrawData(device, stride * commands.size());
    if (!allocation.m_mapped)
        return false;

    auto* destination = allocation.m_mapped;
    if (layout.m_fields.empty())
    {
        for (const auto& command : commands)
        {
            const auto index = items[command.m_renderItemIndex].m_objectIndex;
            std::memcpy(destination, &worldMatrices[index], sizeof(Matrix4x4_SIMD));
            destination += stride;
        }
    }
    else
    {
        // Write-Combined メモリへの重複書き込みを避けるため、可視 Dynamic のパックだけ作業領域を通す
        alignas(16) std::byte stackStaging[256];
        std::vector<std::byte> heapStaging;
        std::byte* staging = stackStaging;
        if (stride > sizeof(stackStaging))
        {
            heapStaging.resize(stride);
            staging = heapStaging.data();
        }

        const std::size_t tailSize = stride > sizeof(Matrix4x4_SIMD) ? stride - sizeof(Matrix4x4_SIMD) : 0;
        for (const auto& command : commands)
        {
            const auto& item = items[command.m_renderItemIndex];
            if (item.m_packedInstance)
                std::memcpy(destination, item.m_packedInstance, stride);
            else if (!item.m_overrides.empty())
            {
                RenderWorld::PackInstance(staging, layout, worldMatrices[item.m_objectIndex], item.m_overrides);
                std::memcpy(destination, staging, stride);
            }
            else
            {
                std::memcpy(destination, &worldMatrices[item.m_objectIndex], sizeof(Matrix4x4_SIMD));
                if (tailSize > 0)
                    std::memcpy(destination + sizeof(Matrix4x4_SIMD),
                        layout.m_defaultTemplate.data() + sizeof(Matrix4x4_SIMD), tailSize);
            }
            destination += stride;
        }
    }

    GetCommandList()->SetGraphicsRootShaderResourceView(
        static_cast<UINT>(DX12RootParameterIndex::InstancesSRV), allocation.m_gpuAddress);
    return true;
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

    // メイン画面の Present まで Queue へ積んでから、フレーム完了のフェンスを打つ
    bool presented = true;
    if (presentMain && (presentTarget || hasHooks))
        presented = presentation.Present();

    // シグナルの送信
    const UINT64 fenceValue = device.NextFenceValue();
    if (!CheckDX12Result(device.GetQueue()->Signal(device.GetFence(), fenceValue), L"Failed to signal frame fence."))
        return false;
    m_FrameContexts[m_frameIndex].fenceValue = device.LastFenceValue();

    return presented;
}

DX12Frames::DrawDataAllocation DX12Frames::AllocateDrawData(ID3D12Device* device, std::size_t byteSize)
{
    // CBVとインスタンスSRVで同じフレーム領域を使い、各開始アドレスを256バイトに揃える
    constexpr auto pageSize = DRAW_DATA_PAGE_SIZE;
    if (byteSize == 0 || byteSize > pageSize)
        return {};

    const auto size = Align256(static_cast<UINT>(byteSize));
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
            return {};

        const HRESULT mapResult = page.resource->Map(0, &readRange, &mappedData);
        if (!CheckDX12Result(mapResult, L"Failed to map frame draw data buffer."))
            return {};
        page.mappedData = static_cast<std::byte*>(mappedData);
        frame.drawDataPages.push_back(std::move(page));
    }

    // 末尾パディングをゼロクリアし、次の Draw が上書きしないように進める
    const auto& page = frame.drawDataPages[offset / pageSize];
    auto* destination = page.mappedData + offset % pageSize;
    std::memset(destination + byteSize, 0, size - byteSize);
    frame.drawDataOffset = offset + size;
    return { destination, page.resource->GetGPUVirtualAddress() + offset % pageSize };
}

D3D12_GPU_VIRTUAL_ADDRESS DX12Frames::UploadDrawData(ID3D12Device* device, std::span<const std::byte> bytes)
{
    const auto allocation = AllocateDrawData(device, std::max<std::size_t>(bytes.size(), 1));
    if (!allocation.m_mapped)
        return 0;

    if (!bytes.empty())
        std::memcpy(allocation.m_mapped, bytes.data(), bytes.size());
    else
        *allocation.m_mapped = std::byte{ 0 };
    return allocation.m_gpuAddress;
}

void DX12Frames::Finalize()
{
    // Frame が使った Upload ページも GPU 完了後にマップ解除する。
    for (auto& frame : m_FrameContexts)
    {
        frame.commandList.Reset();
        frame.commandAllocator.Reset();
        frame.perFrameCB.Reset();
        frame.fenceValue = 0;
        frame.m_materialBindings.clear();
        for (auto& page : frame.drawDataPages)
            page.resource->Unmap(0, nullptr);
        frame.drawDataPages.clear();
        frame.drawDataOffset = 0;
    }
    m_frameIndex = 0;
}

bool DX12Frames::BindMaterial(ID3D12Device* device, const DXMaterial& material)
{
    // このフレームでの初回利用時に Material 定数を確保する
    auto& frame = Current();
    auto binding = frame.m_materialBindings.find(&material);
    if (binding == frame.m_materialBindings.end())
    {
        const std::span<const std::byte> bytes = material.m_constantBuffer;
        if (bytes.size() > D3D12_REQ_CONSTANT_BUFFER_ELEMENT_COUNT * 16u)
        {
            Logger::Error("Material constant buffer exceeds the DX12 limit");
            return false;
        }

        const auto address = UploadDrawData(device, bytes);
        if (address == 0)
            return false;

        binding = frame.m_materialBindings.emplace(&material, address).first;
    }

    // SRV インデックスを含む定数を全 Pass で同じ Root CBV から読む
    frame.commandList->SetGraphicsRootConstantBufferView(
        static_cast<UINT>(DX12RootParameterIndex::PerMaterialCBV), binding->second);
    return true;
}

