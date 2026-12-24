/*=============================================================================

 File   : DX12Frames.cpp
 Desc   : フレーム記録の開始、送信、定数領域を管理する。

------------------------------------------------------------------------------

 Date   : 2026/11/07
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Profiler/Profiler.h"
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
#include <algorithm>
#include <cstring>
#include <numeric>
#include <utility>

namespace Hestia
{
    namespace
    {
        // CBV と Root SRV の開始アドレスに必要な 256 バイト境界へ切り上げる
        constexpr std::size_t Align256(std::size_t size) { return (size + 255) & ~std::size_t{ 255 }; }
    }

    D3D12_GPU_VIRTUAL_ADDRESS DX12CommandRecorder::Upload(std::span<const std::byte> bytes)
    {
        // 空のデータでも有効なアドレスを返すため、最低 1 バイトを確保する
        D3D12_GPU_VIRTUAL_ADDRESS address = 0;
        auto* destination = Allocate(std::max<std::size_t>(bytes.size(), 1), address);
        if (!destination)
            return 0;

        if (!bytes.empty())
            std::memcpy(destination, bytes.data(), bytes.size());
        else
            *destination = std::byte{ 0 };
        return address;
    }

    void DX12CommandRecorder::BindCamera(D3D12_GPU_VIRTUAL_ADDRESS address)
    {
        m_commandList->SetGraphicsRootConstantBufferView(static_cast<UINT>(DX12RootParameterIndex::CameraCBV), address);
    }

    void DX12CommandRecorder::BindLight(D3D12_GPU_VIRTUAL_ADDRESS address)
    {
        m_commandList->SetGraphicsRootConstantBufferView(static_cast<UINT>(DX12RootParameterIndex::LightCBV), address);
    }

    void DX12CommandRecorder::BindTextures(D3D12_GPU_VIRTUAL_ADDRESS address)
    {
        m_commandList->SetGraphicsRootConstantBufferView(static_cast<UINT>(DX12RootParameterIndex::TexturesCBV), address);
    }

    void DX12CommandRecorder::BindComputeView(D3D12_GPU_VIRTUAL_ADDRESS camera, D3D12_GPU_VIRTUAL_ADDRESS light,
        D3D12_GPU_VIRTUAL_ADDRESS textures)
    {
        m_commandList->SetComputeRootConstantBufferView(static_cast<UINT>(DX12RootParameterIndex::CameraCBV), camera);
        m_commandList->SetComputeRootConstantBufferView(static_cast<UINT>(DX12RootParameterIndex::LightCBV), light);
        m_commandList->SetComputeRootConstantBufferView(static_cast<UINT>(DX12RootParameterIndex::TexturesCBV), textures);
    }

    bool DX12CommandRecorder::BindMaterial(const DXMaterial& material)
    {
        // 記録中は Frame Setup で転送済みの番地を引くだけにする
        const auto address = m_frames->FindMaterial(material);
        if (address == 0)
            return false;

        // SRV インデックスを含む定数を全 Pass で同じ Root CBV から読む
        m_commandList->SetGraphicsRootConstantBufferView(
            static_cast<UINT>(DX12RootParameterIndex::PerMaterialCBV), address);
        return true;
    }

    bool DX12CommandRecorder::BindInstances(const InstanceLayout& layout,
        std::span<const DrawCommand> commands, std::span<const RenderItem> items)
    {
        // 1 ページに収まらないバッチは転送しない
        const auto stride = layout.stride;
        if (commands.empty() || stride == 0 || commands.size() > DX12Frames::DRAW_DATA_PAGE_SIZE / stride)
            return false;

        // 一時バッファを介さず Upload ページへ直接書き込み、0 埋めと二重コピーを省く
        D3D12_GPU_VIRTUAL_ADDRESS address = 0;
        auto* destination = Allocate(stride * commands.size(), address);
        if (!destination)
            return false;

        // インスタンス用フィールドがない Shader には World 行列だけを並べる
        if (layout.fields.empty())
        {
            for (const auto& command : commands)
            {
                std::memcpy(destination, items[command.renderItemIndex].world, sizeof(Matrix4x4_SIMD));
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
                // Static はパック済み、Dynamic の上書きは作業領域でパックしてから転送する
                const auto& item = items[command.renderItemIndex];
                if (item.packedInstance)
                    std::memcpy(destination, item.packedInstance, stride);
                else if (!item.overrides.empty())
                {
                    RenderWorld::PackInstance(staging, layout, *item.world, item.overrides);
                    std::memcpy(destination, staging, stride);
                }
                else
                {
                    // 上書きなしは行列の後ろへ既定値テンプレートの残りを写す
                    std::memcpy(destination, item.world, sizeof(Matrix4x4_SIMD));
                    if (tailSize > 0)
                        std::memcpy(destination + sizeof(Matrix4x4_SIMD),
                            layout.defaultTemplate.data() + sizeof(Matrix4x4_SIMD), tailSize);
                }
                destination += stride;
            }
        }

        // 書き込んだインスタンス列を Root SRV として接続する
        m_commandList->SetGraphicsRootShaderResourceView(
            static_cast<UINT>(DX12RootParameterIndex::InstancesSRV), address);
        return true;
    }

    void DX12CommandRecorder::BindPreviousWorlds(std::span<const DrawCommand> commands, std::span<const RenderItem> items)
    {
        // インスタンスの幅は行列以上なので、BindInstances が収まった件数なら必ず 1 ページに収まる
        D3D12_GPU_VIRTUAL_ADDRESS address = 0;
        auto* destination = Allocate(sizeof(Matrix4x4_SIMD) * commands.size(), address);
        for (const auto& command : commands)
        {
            std::memcpy(destination, items[command.renderItemIndex].previousWorld, sizeof(Matrix4x4_SIMD));
            destination += sizeof(Matrix4x4_SIMD);
        }
        m_commandList->SetGraphicsRootShaderResourceView(
            static_cast<UINT>(DX12RootParameterIndex::PreviousWorldsSRV), address);
    }

    void DX12CommandRecorder::DrawMesh(const DX12Resources& resources, const DXMesh& mesh, const SubMesh& range,
        PrimitiveTopologyType topology, std::span<const VertexStream> streams, UINT instanceCount)
    {
        // Mesh に必要な Stream がない場合は共通バッファで補う
        std::array<D3D12_VERTEX_BUFFER_VIEW, static_cast<std::size_t>(VertexStream::Count)> views{};
        for (const auto stream : streams)
            views[static_cast<std::size_t>(stream)] = resources.GetVertexBuffer(mesh, stream).view;

        // Shader Pass のトポロジで SubMesh の範囲を描画する
        m_commandList->IASetPrimitiveTopology(DX12Frames::ToPrimitiveTopology(topology));
        m_commandList->IASetVertexBuffers(0, static_cast<UINT>(views.size()), views.data());
        m_commandList->IASetIndexBuffer(&mesh.indexView);
        m_commandList->DrawIndexedInstanced(range.indexCount, instanceCount, range.firstIndex, 0, 0);
    }

    ID3D12CommandList* DX12CommandRecorder::Close()
    {
        CheckDX12Result(m_commandList->Close(), "Failed to close a frame command list.");
        return m_commandList;
    }

    std::byte* DX12CommandRecorder::Allocate(std::size_t byteSize, D3D12_GPU_VIRTUAL_ADDRESS& address)
    {
        // CBV とインスタンス SRV で同じ領域を使い、各開始アドレスを 256 バイトに揃える
        const auto size = Align256(byteSize);
        if (byteSize == 0 || size > DX12Frames::DRAW_DATA_PAGE_SIZE)
            return nullptr;

        // ロックを取る回数を減らすため、足りないときだけまとめて予約し直す。残りは捨てる
        if (size > m_blockRemaining)
        {
            const auto blockSize = std::max(size, DX12Frames::DRAW_DATA_BLOCK_SIZE);
            const auto block = m_frames->ReserveDrawData(blockSize);
            m_block = block.mapped;
            m_blockAddress = block.gpuAddress;
            m_blockRemaining = blockSize;
        }

        // 末尾パディングをゼロクリアして切り出す
        auto* destination = m_block;
        address = m_blockAddress;
        std::memset(destination + byteSize, 0, size - byteSize);
        m_block += size;
        m_blockAddress += size;
        m_blockRemaining -= size;
        return destination;
    }

    void DX12Frames::CreateCommandLists(ID3D12Device* device, [[maybe_unused]] UINT64 timestampFrequency)
    {
        // フレームの途中で作るとそのフレームにだけ作成のコストが乗るため、初期化で既定の本数を作る
        m_device = device;
        for (auto& frame : m_frameContexts)
        {
            for (std::size_t i = 0; i < INITIAL_COMMAND_LIST_COUNT; ++i)
                AddCommandList(frame);

#if HESTIA_PROFILE_GPU
            m_timestampFrequency = timestampFrequency;
            if (m_timestampFrequency != 0)
            {
                // 各Fenceで保護されるQueryとReadbackを用意し、確保に失敗した枠は描画のみ継続する
                const D3D12_QUERY_HEAP_DESC queryDesc{ D3D12_QUERY_HEAP_TYPE_TIMESTAMP, TIMESTAMP_QUERY_COUNT, 0 };
                const CD3DX12_HEAP_PROPERTIES readbackHeap(D3D12_HEAP_TYPE_READBACK);
                const auto buffer = CD3DX12_RESOURCE_DESC::Buffer(TIMESTAMP_QUERY_COUNT * sizeof(UINT64));
                if (SUCCEEDED(device->CreateQueryHeap(&queryDesc, IID_PPV_ARGS(frame.timestampHeap.GetAddressOf()))) &&
                    FAILED(device->CreateCommittedResource(&readbackHeap, D3D12_HEAP_FLAG_NONE, &buffer,
                        D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(frame.timestampReadback.GetAddressOf()))))
                    frame.timestampHeap.Reset();
            }
#endif
        }
    }

    void DX12Frames::AddCommandList(FrameContext& frame)
    {
        CommandListEntry entry;
        CheckDX12Result(m_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
            IID_PPV_ARGS(entry.allocator.GetAddressOf())), "Failed to create command allocator.");
        CheckDX12Result(m_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, entry.allocator.Get(), nullptr,
            IID_PPV_ARGS(entry.commandList.GetAddressOf())), "Failed to create command list.");

        // 借りるときに Reset するため、閉じた状態で置く
        entry.commandList->Close();
        frame.commandLists.push_back(std::move(entry));
    }

    void DX12Frames::BeginDraw(DX12Device& device, const DX12Pipelines& pipelines,
        const DX12Descriptors& descriptors, bool hasViews, const PerFrameConstants& constants,
        [[maybe_unused]] std::uint64_t profileFrameId, [[maybe_unused]] ProfileRecordMode profileMode)
    {
        // 記録先を次の FrameContext へ進める
        m_frameIndex = (m_frameIndex + 1) % DX12_FRAME_COUNT;
        FrameContext& frame = m_frameContexts[m_frameIndex];

        // この Frame の前回の利用が終わるまで、Allocator や定数を書き換えない。
        if (frame.fenceValue != 0 && device.GetFence()->GetCompletedValue() < frame.fenceValue)
        {
            HE_PROFILE_BREAKDOWN(RenderBreakdownCategory::GPUWait);
            CheckDX12Result(device.GetFence()->SetEventOnCompletion(frame.fenceValue, device.GetFenceEvent()),
                "Failed to set the frame fence event.");
            if (WaitForSingleObject(device.GetFenceEvent(), INFINITE) != WAIT_OBJECT_0)
                Logger::Fatal("Failed to wait for the frame fence (Win32 " + std::to_string(GetLastError()) + ")");
        }

#if HESTIA_PROFILE_GPU
        // Fence 完了を確認した後なので、前回この枠で計測した Timestamp を回収できる
        CollectGpuTimestamps(frame);
#endif

        // Fence が完了したプールと Upload 領域を先頭から再利用する
        frame.usedCommandLists = 0;
        frame.materialBindings.clear();
        frame.drawDataOffset = 0;

        // ビューのあるフレームだけ、各リストに Bindless の共通ヒープと Root Signature を設定させる
        m_shaderVisibleHeap = descriptors.GetShaderVisibleHeap();
        m_rootSignature = pipelines.GetRootSignature();
        m_frameConstants = 0;
        if (hasViews)
        {
            // 定数は 1 ページに収まり、確保の D3D12 の失敗は Fatal のため、アドレスは常に有効
            m_frameConstants = UploadDrawData(std::as_bytes(std::span(&constants, 1)));
        }

#if HESTIA_PROFILE_GPU
        // 計測するフレームだけ、最初に送るリストへフレーム全体の開始 Timestamp を記録する
        frame.gpuFrameId = frame.timestampHeap && profileMode != ProfileRecordMode::Off ? profileFrameId : 0;
        frame.gpuMode = profileMode;
        frame.gpuScopeCount.store(0, std::memory_order_relaxed);
        m_beginList = nullptr;
        if (frame.gpuFrameId != 0)
        {
            auto recorder = BeginRecord();
            recorder.GetCommandList()->EndQuery(frame.timestampHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0);
            m_beginList = recorder.Close();
        }
#endif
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

        // 前回の利用は BeginDraw の Fence 待ちで終わっている
        CheckDX12Result(allocator->Reset(), "Failed to reset a frame command allocator.");
        CheckDX12Result(commandList->Reset(allocator, nullptr), "Failed to reset a frame command list.");

        // 各リストは単独で描けるよう、共通ヒープ・Root Signature・フレーム定数を自分で設定する
        if (m_frameConstants != 0)
        {
            ID3D12DescriptorHeap* heaps[] = { m_shaderVisibleHeap };
            commandList->SetDescriptorHeaps(1, heaps);
            commandList->SetGraphicsRootSignature(m_rootSignature);
            commandList->SetGraphicsRootConstantBufferView(
                static_cast<UINT>(DX12RootParameterIndex::PerFrameCBV), m_frameConstants);

            // CS も同じ Root Signature を使う。描画の設定とは別に持たれるので両方へ設定する
            commandList->SetComputeRootSignature(m_rootSignature);
            commandList->SetComputeRootConstantBufferView(
                static_cast<UINT>(DX12RootParameterIndex::PerFrameCBV), m_frameConstants);
        }
        return DX12CommandRecorder(*this, commandList);
    }

    D3D_PRIMITIVE_TOPOLOGY DX12Frames::ToPrimitiveTopology(PrimitiveTopologyType topology)
    {
        switch (topology)
        {
        case PrimitiveTopologyType::Line:  return D3D_PRIMITIVE_TOPOLOGY_LINELIST;
        case PrimitiveTopologyType::Point: return D3D_PRIMITIVE_TOPOLOGY_POINTLIST;
        default:                           return D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
        }
    }

    void DX12Frames::EndDraw(DX12Device& device, DX12Presentation& presentation,
        const DX12Descriptors& descriptors, bool presentMain, ViewTextures* presentTarget,
        std::span<ViewTextures* const> drawnTargets, std::span<const std::unique_ptr<IOverlayHook>> overlayHooks,
        std::size_t slotIndex, std::span<ID3D12CommandList* const> commandLists)
    {
        // オーバーレイと BackBuffer の準備は、最後に送るリストへレンダースレッドが記録する
        auto recorder = BeginRecord();
        ID3D12GraphicsCommandList* commandList = recorder.GetCommandList();
        const bool hasHooks = !overlayHooks.empty();

        // 出力先ターゲットとオーバーレイフックの組み合わせに応じて BackBuffer を準備する
        if (hasHooks)
        {
            HE_PROFILE_GPU_SCOPE(recorder, "Overlay", GpuBreakdownCategory::Overlay);
            presentation.TransitionTargetsForOverlay(commandList, drawnTargets);
            D3D12_CPU_DESCRIPTOR_HANDLE backBufferRtv{};
            if (presentMain)
            {
                // コピー元があれば BackBuffer へ写した上に重ね、なければクリアした BackBuffer へ描く
                if (presentTarget)
                {
                    presentation.RecordBackBufferCopy(commandList, descriptors, *presentTarget, true);
                    backBufferRtv = presentation.GetCurrentBackBufferRtv(descriptors);
                }
                else
                    backBufferRtv = presentation.PrepareBackBufferForOverlay(commandList, descriptors, true);
            }

            // 最小化中は commandList を null にし、フックに記録させない
            const OverlayContext context{
                device.GetDevice(),
                presentMain ? commandList : nullptr,
                backBufferRtv,
                slotIndex,
                &presentation
            };
            HE_PROFILE_BREAKDOWN(RenderBreakdownCategory::OverlayRender);
            HE_PROFILE_SCOPE("Record Main Overlay");
            for (const auto& hook : overlayHooks)
                hook->RecordMain(context);

            if (presentMain)
                presentation.EndOverlayDraw(commandList);
        }
        else if (presentMain && presentTarget)
        {
            // オーバーレイがなければ描画先を BackBuffer へコピーするだけ
            HE_PROFILE_GPU_SCOPE(recorder, "Overlay", GpuBreakdownCategory::Overlay);
            presentation.RecordBackBufferCopy(commandList, descriptors, *presentTarget, false);
        }

        {
            HE_PROFILE_BREAKDOWN(RenderBreakdownCategory::Submit);

#if HESTIA_PROFILE_GPU
            // 全区間の末尾を記録し、予約済みの区間だけを回収対象にする
            auto& frame = Current();
            if (frame.gpuFrameId != 0)
            {
                const auto scopeCount = std::min<UINT>(frame.gpuScopeCount.load(), static_cast<UINT>(frame.gpuScopes.size()));
                commandList->EndQuery(frame.timestampHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 1);
                commandList->ResolveQueryData(frame.timestampHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP,
                    0, 2 + scopeCount * 2, frame.timestampReadback.Get(), 0);
            }
#endif
            recorder.Close();

            // フレーム全体の開始、パスとパス間、オーバーレイの順に 1 回で送る
            HE_PROFILE_SCOPE("Execute Command Lists");
            std::vector<ID3D12CommandList*> submitted;
            submitted.reserve(commandLists.size() + 2);
#if HESTIA_PROFILE_GPU
            if (m_beginList)
                submitted.push_back(m_beginList);
#endif
            submitted.insert(submitted.end(), commandLists.begin(), commandLists.end());
            submitted.push_back(commandList);
            device.GetQueue()->ExecuteCommandLists(static_cast<UINT>(submitted.size()), submitted.data());
        }

        // 同じフレームの外部出力処理も、完了を示す Signal より前に実行する
        if (hasHooks)
        {
            HE_PROFILE_BREAKDOWN(RenderBreakdownCategory::OverlayRender);
            HE_PROFILE_SCOPE("Submit Platform Windows");
            for (const auto& hook : overlayHooks)
                hook->PostExecute();
        }

        // メイン画面の Present まで Queue へ積んでから、フレーム完了のフェンスを打つ
        if (presentMain && (presentTarget || hasHooks))
        {
            HE_PROFILE_BREAKDOWN(RenderBreakdownCategory::OverlayRender);
            HE_PROFILE_SCOPE("Present");
            presentation.Present();
        }

        // シグナルの送信
        const UINT64 fenceValue = device.NextFenceValue();
        CheckDX12Result(device.GetQueue()->Signal(device.GetFence(), fenceValue), "Failed to signal frame fence.");
        // この値の完了まで、次の BeginDraw はこの FrameContext を再利用しない
        m_frameContexts[m_frameIndex].fenceValue = device.LastFenceValue();

#if HESTIA_PROFILE_GPU
        Current().gpuPending = Current().gpuFrameId != 0;
#endif
    }

#if HESTIA_PROFILE_GPU
    std::uint16_t DX12Frames::AllocateGpuScope(const char* name, GpuBreakdownCategory category, std::uint16_t parent)
    {
        auto& frame = Current();
        if (frame.gpuFrameId == 0)
            return NO_PARENT_SCOPE;

        // 添字だけを原子的に進め、要素は予約したスレッドだけが書く。上限を超えた予約は記録しない
        const auto index = frame.gpuScopeCount.fetch_add(1, std::memory_order_relaxed);
        if (index >= frame.gpuScopes.size())
            return NO_PARENT_SCOPE;

        // 親は子より先に予約され、発行前に書き終えているため深さを読める
        const auto depth = parent == NO_PARENT_SCOPE ? 0 : frame.gpuScopes[parent].depth + 1;
        const auto* label = frame.gpuMode == ProfileRecordMode::FullHistory ? name : "";
        frame.gpuScopes[index] = { label, 0.0, 0.0, parent,
            static_cast<std::uint16_t>(depth), static_cast<std::uint8_t>(category) };
        return static_cast<std::uint16_t>(index);
    }

    void DX12Frames::WriteGpuTimestamp(ID3D12GraphicsCommandList* commandList, std::uint16_t scope, bool end)
    {
        if (scope == NO_PARENT_SCOPE)
            return;

        commandList->EndQuery(Current().timestampHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP,
            2 + scope * 2 + (end ? 1 : 0));
    }

    DX12Frames::GpuScope::GpuScope(DX12CommandRecorder& recorder, const char* name, GpuBreakdownCategory category,
        std::uint16_t parent)
        : m_frames(recorder.GetFrames()), m_commandList(recorder.GetCommandList())
    {
        m_index = m_frames.AllocateGpuScope(name, category, parent);
        m_frames.WriteGpuTimestamp(m_commandList, m_index, false);
    }

    DX12Frames::GpuScope::~GpuScope()
    {
        m_frames.WriteGpuTimestamp(m_commandList, m_index, true);
    }

    void DX12Frames::CollectGpuTimestamps(FrameContext& frame)
    {
        if (!std::exchange(frame.gpuPending, false))
            return;

        // SlotのFence完了後にだけGPUからの書き込み済み領域を読む
        const auto scopeCount = std::min<UINT>(frame.gpuScopeCount.load(), static_cast<UINT>(frame.gpuScopes.size()));
        const D3D12_RANGE readRange{ 0, (2 + scopeCount * 2) * sizeof(UINT64) };
        void* data = nullptr;
        if (FAILED(frame.timestampReadback->Map(0, &readRange, &data)))
            return;

        // ticks[0]・ticks[1] はフレーム全体の開始・終了。区間はフレーム開始からの経過時間にする
        const auto* ticks = static_cast<const UINT64*>(data);
        const double tickMs = 1000.0 / static_cast<double>(m_timestampFrequency);
        GpuFrameRecord gpu;
        gpu.totalMs = gpu.workMs = static_cast<float>((ticks[1] - ticks[0]) * tickMs);

        // Breakdownは最上位の区間だけを集計し、Cascadeなど子の時間を重複させない
        const bool storeScopes = frame.gpuMode == ProfileRecordMode::FullHistory;
        if (storeScopes)
            gpu.scopes.reserve(scopeCount);
        for (UINT i = 0; i < scopeCount; ++i)
        {
            auto event = frame.gpuScopes[i];
            event.startMs = (ticks[2 + i * 2] - ticks[0]) * tickMs;
            event.endMs = (ticks[3 + i * 2] - ticks[0]) * tickMs;
            if (event.parentIndex == NO_PARENT_SCOPE)
                gpu.breakdown[event.section] += static_cast<float>(event.endMs - event.startMs);
            if (storeScopes)
                gpu.scopes.push_back(event);
        }
        const D3D12_RANGE writtenRange{ 0, 0 };
        frame.timestampReadback->Unmap(0, &writtenRange);

        // 最上位の区間で説明できない残りを Others に計上して提出する
        const float knownMs = std::accumulate(gpu.breakdown.begin(), gpu.breakdown.end(), 0.0f);
        gpu.breakdown[static_cast<std::size_t>(GpuBreakdownCategory::Others)] = std::max(0.0f, gpu.totalMs - knownMs);
        Profiler::SubmitGpuFrame(frame.gpuFrameId, std::move(gpu), frame.gpuMode);
    }
#endif

    DX12Frames::DrawDataAllocation DX12Frames::ReserveDrawData(std::size_t alignedSize)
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
            CheckDX12Result(m_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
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
        // 空のデータでも有効なアドレスを返すため、最低 1 バイトを確保する
        const auto byteSize = std::max<std::size_t>(bytes.size(), 1);
        const auto size = Align256(byteSize);
        if (size > DRAW_DATA_PAGE_SIZE)
            return 0;

        // 末尾パディングまでゼロクリアして書き込む
        const auto allocation = ReserveDrawData(size);
        std::memset(allocation.mapped, 0, size);
        if (!bytes.empty())
            std::memcpy(allocation.mapped, bytes.data(), bytes.size());
        return allocation.gpuAddress;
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

    void DX12Frames::Finalize()
    {
        // Frame が使った Upload ページも GPU 完了後にマップ解除する。
        for (auto& frame : m_frameContexts)
        {
            frame.commandLists.clear();
            frame.usedCommandLists = 0;
#if HESTIA_PROFILE_GPU
            frame.timestampHeap.Reset();
            frame.timestampReadback.Reset();
            frame.gpuPending = false;
#endif
            frame.fenceValue = 0;
            frame.materialBindings.clear();
            for (auto& page : frame.drawDataPages)
                page.resource->Unmap(0, nullptr);
            frame.drawDataPages.clear();
            frame.drawDataOffset = 0;
        }
        m_frameIndex = 0;
        m_device = nullptr;
        m_frameConstants = 0;
        m_warnedCommandListGrowth = false;
#if HESTIA_PROFILE_GPU
        m_beginList = nullptr;
#endif
    }

    void DX12Frames::PrepareMaterial(const DXMaterial& material)
    {
        // 失敗も 0 として記録し、同じフレームで転送を繰り返さない
        auto& frame = Current();
        const auto [binding, inserted] = frame.materialBindings.try_emplace(&material, 0);
        if (!inserted)
            return;

        const std::span<const std::byte> bytes = material.constantBuffer;
        if (bytes.size() > D3D12_REQ_CONSTANT_BUFFER_ELEMENT_COUNT * 16u)
        {
            Logger::Error("Material constant buffer exceeds the DX12 limit");
            return;
        }
        binding->second = UploadDrawData(bytes);
    }

    D3D12_GPU_VIRTUAL_ADDRESS DX12Frames::FindMaterial(const DXMaterial& material) const
    {
        // パスの記録中は表を書き換えないため、複数のジョブから同時に読める
        const auto& bindings = Current().materialBindings;
        const auto binding = bindings.find(&material);
        return binding == bindings.end() ? 0 : binding->second;
    }
}
