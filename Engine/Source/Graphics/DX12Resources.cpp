/*=============================================================================

 File   : DX12Resources.cpp
 Desc   : GPU Asset とアップロードを管理する。

------------------------------------------------------------------------------

 Date   : 2026/11/07
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Graphics/DX12Resources.h"

#include "Asset/Material.h"
#include "Asset/MaterialShader.h"
#include "Graphics/DX12Device.h"
#include "Graphics/DX12Descriptors.h"
#include "Graphics/DX12Support.h"
#include "Graphics/IRenderPass.h"
#include "D3DX12/d3dx12.h"

#include <cstring>

namespace Hestia
{
    namespace
    {
        // 転送先の Default Heap か、転送元の Upload Heap に Resource を作る
        ComPtr<ID3D12Resource> CreateResource(const DX12Device& device, D3D12_HEAP_TYPE heapType, const D3D12_RESOURCE_DESC& desc)
        {
            const CD3DX12_HEAP_PROPERTIES heap(heapType);
            const auto state = heapType == D3D12_HEAP_TYPE_UPLOAD ? D3D12_RESOURCE_STATE_GENERIC_READ : D3D12_RESOURCE_STATE_COPY_DEST;
            ComPtr<ID3D12Resource> resource;
            CheckDX12Result(device.GetDevice()->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr,
                IID_PPV_ARGS(resource.GetAddressOf())), "Failed to create a mesh or texture resource.");
            return resource;
        }
    }

    void DX12Resources::Initialize(ID3D12Device* device)
    {
        // 送信ごとに順に使う Allocator と、閉じた状態の転送の記録先を用意する
        for (auto& allocator : m_uploadAllocators)
            CheckDX12Result(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                IID_PPV_ARGS(allocator.GetAddressOf())), "Failed to create the upload command allocator.");
        CheckDX12Result(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, m_uploadAllocators[0].Get(), nullptr,
            IID_PPV_ARGS(m_uploadList.GetAddressOf())), "Failed to create the upload command list.");
        CheckDX12Result(m_uploadList->Close(), "Failed to close the upload command list.");
    }

    uint32_t DX12Resources::ResolveTextureIndex(AssetHandle<Texture> handle, const DXTexture& fallback) const
    {
        const auto* texture = GetTexture(handle);
        return texture ? texture->srvIndex : fallback.srvIndex;
    }

    void DX12Resources::SyncMaterial(const MaterialSyncData& data)
    {
        if (!data.handle.IsValid())
            return;

        // 並べ替えのキーの幅に収まることを、登録のときに 1 回だけ確かめる
        constexpr std::uint32_t INDEX_LIMIT = 1u << SortKey::INDEX_BITS;
        if (data.handle.index >= INDEX_LIMIT || (data.shader && (data.shader->GetHandle().index >= INDEX_LIMIT ||
            data.shader->GetPasses().size() > (1u << SortKey::PASS_BITS))))
            Logger::Fatal("Material or MaterialShader index exceeds the sort key range.");

        // 再同期では既存の DXMaterial を上書きし、RenderWorld が借用するアドレスを保つ
        auto* entry = m_gpuMaterials.Get(data.handle);
        if (!entry)
            entry = &m_gpuMaterials.Register(data.handle, {});
        entry->shader = data.shader;
        entry->handleIndex = data.handle.index;
        entry->constantBuffer = ResolveConstants(data.properties);
    }

    std::vector<std::byte> DX12Resources::ResolveConstants(const PackedProperties& properties) const
    {
        auto constants = properties.constants;
        for (const auto& texture : properties.textures)
        {
            const auto srvIndex = ResolveTextureIndex(texture.handle, texture.blackFallback ? m_blackTexture : m_whiteTexture);
            std::memcpy(constants.data() + texture.offset, &srvIndex, sizeof(srvIndex));
        }
        return constants;
    }

    const DXMaterial* DX12Resources::GetMaterial(const Material* material) const
    {
        // Handle は登録後に変わらないので、レンダースレッドからも読める
        return material ? GetMaterial(material->GetHandle()) : nullptr;
    }

    MaterialSyncData DX12Resources::BuildMaterialSyncData(const Material& material)
    {
        const auto* shader = material.GetShader();
        return { material.GetHandle(), shader,
            shader ? shader->GetPropertyLayout().Pack(material.GetPropertyValues()) : PackedProperties{} };
    }

    void DX12Resources::Update(const DX12Device& device)
    {
        // 同じ Queue で送った転送の完了順に Upload Resource を解放する。
        const auto completedValue = device.GetFence()->GetCompletedValue();
        while (!m_waitingResources.empty() && completedValue >= m_waitingResources.front().fenceValue)
        {
#if HESTIA_PROFILER_ENABLED
            m_waitingUploadBytes -= m_waitingResources.front().uploadBytes;
#endif
            m_waitingResources.pop();
        }
    }

    void DX12Resources::Finalize()
    {
        // GPU の完了後に登録済み Asset と代替資源をまとめて解放する。
        m_gpuMeshes.Clear();
        m_gpuTextures.Clear();
        m_gpuMaterials.Clear();
        m_defaultStreamBuffers = {};
        m_defaultVertexCount = 0;
        m_whiteTexture = {};
        m_blackTexture = {};
        while (!m_waitingResources.empty())
            m_waitingResources.pop();
        m_pendingUploads.clear();
        m_uploadList.Reset();
        m_uploadAllocators = {};
        m_uploadAllocatorFences = {};
        m_uploadAllocatorIndex = 0;
        m_uploadRecording = false;
#if HESTIA_PROFILER_ENABLED
        m_waitingUploadBytes = 0;
#endif
    }

#if HESTIA_PROFILER_ENABLED
    void DX12Resources::GatherMemoryStats(MemoryStats& stats) const
    {
        stats.gpuMeshCount = m_gpuMeshes.GetCount();
        stats.gpuTextureCount = m_gpuTextures.GetCount() +
            (m_whiteTexture.resource ? 1 : 0) + (m_blackTexture.resource ? 1 : 0);
        stats.gpuMaterialCount = m_gpuMaterials.GetCount();
        stats.uploadBufferBytes = m_waitingUploadBytes;
    }
#endif

    const DXVertexBuffer& DX12Resources::GetVertexBuffer(const DXMesh& mesh, VertexStream stream) const
    {
        // Mesh にない任意属性は、同じスロットに共用の既定値を供給する。
        const auto index = static_cast<std::size_t>(stream);
        const auto& buffer = mesh.streams[index];
        return buffer.resource ? buffer : m_defaultStreamBuffers[index];
    }

    ComPtr<ID3D12Resource> DX12Resources::CreateBuffer(DX12Device& device, std::span<const std::byte> data,
        D3D12_RESOURCE_STATES finalState)
    {
        // Default Heap と転送用 Upload Heap を作成
        const auto desc = CD3DX12_RESOURCE_DESC::Buffer(data.size());
        auto resource = CreateResource(device, D3D12_HEAP_TYPE_DEFAULT, desc);
        auto upload = CreateResource(device, D3D12_HEAP_TYPE_UPLOAD, desc);

        // 呼び出し元のデータを Upload Resource へコピー
        void* mappedData = nullptr;
        CheckDX12Result(upload->Map(0, nullptr, &mappedData), "Failed to map buffer upload resource.");
        std::memcpy(mappedData, data.data(), data.size());
        upload->Unmap(0, nullptr);

        // 今回の送信にまとめる記録先へ、Default Heap へのコピーと使うときの状態への遷移を記録する
        auto* commandList = BeginUploadRecording(device);
        commandList->CopyBufferRegion(resource.Get(), 0, upload.Get(), 0, data.size());
        const auto barrier = CD3DX12_RESOURCE_BARRIER::Transition(
            resource.Get(), D3D12_RESOURCE_STATE_COPY_DEST, finalState);
        commandList->ResourceBarrier(1, &barrier);
        KeepUntilUploaded(std::move(upload), resource);
        return resource;
    }

    template<class Vertex>
    DXVertexBuffer DX12Resources::CreateVertexBuffer(DX12Device& device, const std::vector<Vertex>& vertices)
    {
        const auto bytes = std::as_bytes(std::span(vertices));
        DXVertexBuffer result{ CreateBuffer(device, bytes, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER) };
        result.view = { result.resource->GetGPUVirtualAddress(), static_cast<UINT>(bytes.size()), sizeof(Vertex) };
        return result;
    }

    void DX12Resources::EnsureDefaultStreams(DX12Device& device, size_t vertexCount)
    {
        if (m_defaultVertexCount >= vertexCount)
            return;
        m_defaultVertexCount = vertexCount;

        const auto recreate = [&]<class Vertex>(VertexStream stream, const Vertex& value)
        {
            // 旧バッファは送信済みの描画が参照し得るため、最後に発行した Fence の完了まで保持する
            auto& buffer = m_defaultStreamBuffers[static_cast<size_t>(stream)];
            if (buffer.resource)
                m_waitingResources.push({ std::move(buffer.resource), device.LastFenceValue() });
            buffer = CreateVertexBuffer(device, std::vector<Vertex>(vertexCount, value));
        };

        // 法線・接線と UV は各型の既定値、頂点カラーは白で補う
        recreate(VertexStream::NormalTangent, NormalTangentVertex{});
        recreate(VertexStream::PrimaryTexCoord, PrimaryTexCoordVertex{});
        recreate(VertexStream::Color, ColorVertex{ { 1.0f, 1.0f, 1.0f, 1.0f } });
    }

    ID3D12GraphicsCommandList* DX12Resources::BeginUploadRecording(DX12Device& device)
    {
        if (!m_uploadRecording)
        {
            // この Allocator で前回送った転送の完了を待ってから再利用する（通常はフレームの待機で完了済み）
            auto& allocator = m_uploadAllocators[m_uploadAllocatorIndex];
            device.WaitForFenceValue(m_uploadAllocatorFences[m_uploadAllocatorIndex]);
            CheckDX12Result(allocator->Reset(), "Failed to reset the upload command allocator.");
            CheckDX12Result(m_uploadList->Reset(allocator.Get(), nullptr), "Failed to reset the upload command list.");
            m_uploadRecording = true;
        }
        return m_uploadList.Get();
    }

    void DX12Resources::KeepUntilUploaded(ComPtr<ID3D12Resource> upload, ComPtr<ID3D12Resource> destination)
    {
        // Fence 値は送信時に決まるため、それまでは未送信の一覧に置く。Upload 側だけを統計に計上する
#if HESTIA_PROFILER_ENABLED
        const auto uploadBytes = upload->GetDesc().Width;
        m_waitingUploadBytes += uploadBytes;
        m_pendingUploads.push_back({ std::move(upload), 0, uploadBytes });
#else
        m_pendingUploads.push_back({ std::move(upload), 0 });
#endif
        m_pendingUploads.push_back({ std::move(destination), 0 });
    }

    void DX12Resources::SubmitUploads(DX12Device& device)
    {
        if (!m_uploadRecording)
            return;

        // 記録した転送をまとめて 1 回で送信し、その Fence 値を Allocator と保持中の資源に付ける
        m_uploadRecording = false;
        CheckDX12Result(m_uploadList->Close(), "Failed to close the upload command list.");
        ID3D12CommandList* commandLists[] = { m_uploadList.Get() };
        device.GetQueue()->ExecuteCommandLists(1, commandLists);
        const UINT64 fenceValue = device.NextFenceValue();
        CheckDX12Result(device.GetQueue()->Signal(device.GetFence(), fenceValue), "Failed to signal upload.");

        m_uploadAllocatorFences[m_uploadAllocatorIndex] = fenceValue;
        m_uploadAllocatorIndex = (m_uploadAllocatorIndex + 1) % m_uploadAllocators.size();
        for (auto& resource : m_pendingUploads)
        {
            resource.fenceValue = fenceValue;
            m_waitingResources.push(std::move(resource));
        }
        m_pendingUploads.clear();
    }

    DXTexture DX12Resources::CreateTexture(DX12Device& device, DX12Descriptors& descriptors, const TextureDesc& desc,
        const void* pixels, size_t rowPitch, size_t slicePitch)
    {
        // Default Heap と転送用 Upload Heap を作成。転送するのは先頭の Mip だけのため、Mip は 1 つで作る（TextureDesc::IsValid も 1 Mip に限る）
        const auto format = desc.format == TextureFormat::RGBA8Srgb ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM;
        DXTexture texture{ CreateResource(device, D3D12_HEAP_TYPE_DEFAULT,
            CD3DX12_RESOURCE_DESC::Tex2D(format, desc.width, desc.height, 1, 1)) };
        auto upload = CreateResource(device, D3D12_HEAP_TYPE_UPLOAD,
            CD3DX12_RESOURCE_DESC::Buffer(GetRequiredIntermediateSize(texture.resource.Get(), 0, 1)));

        // 今回の送信にまとめる記録先へ、画素のコピーと使うときの状態への遷移を記録する
        auto* commandList = BeginUploadRecording(device);
        const D3D12_SUBRESOURCE_DATA subresource{ pixels, static_cast<LONG_PTR>(rowPitch), static_cast<LONG_PTR>(slicePitch) };
        if (UpdateSubresources(commandList, texture.resource.Get(), upload.Get(), 0, 0, 1, &subresource) == 0)
            Logger::Fatal("Failed to record the texture upload.");
        const auto barrier = CD3DX12_RESOURCE_BARRIER::Transition(texture.resource.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        commandList->ResourceBarrier(1, &barrier);
        KeepUntilUploaded(std::move(upload), texture.resource);

        // 転送を記録した Texture に SRV を割り当てる。描画は同じ Queue で送信の後に実行される
        descriptors.CreateShaderResourceView(device.GetDevice(), texture.resource.Get(), texture.srvIndex);
        return texture;
    }

    void DX12Resources::CreateDefaultTextures(DX12Device& device, DX12Descriptors& descriptors)
    {
        constexpr TextureDesc desc{ .width = 1, .height = 1 };
        constexpr std::array<uint8_t, 4> white{ 255, 255, 255, 255 };
        // 画面用のテクスチャの代わりにもなるので、a が割合を表すものを読んでも「値がない」になるよう 0 にする
        constexpr std::array<uint8_t, 4> black{};
        m_whiteTexture = CreateTexture(device, descriptors, desc, white.data(), white.size(), white.size());
        m_blackTexture = CreateTexture(device, descriptors, desc, black.data(), black.size(), black.size());
    }

    void DX12Resources::UploadMesh(DX12Device& device, AssetHandle<Mesh> handle, const Mesh& mesh)
    {
        // 並べ替えのキーの幅に収まることを、登録のときに 1 回だけ確かめる
        if (handle.index >= (1u << SortKey::INDEX_BITS) || mesh.GetSubMeshCount() > (1u << SortKey::SUB_MESH_BITS))
            Logger::Fatal("Mesh index or SubMesh count exceeds the sort key range.");

        // 存在する Stream だけを作成し、ない Stream は描画時に既定値バッファで補う
        EnsureDefaultStreams(device, mesh.positions.size());
        DXMesh gpuMesh;
        const auto createStream = [&](VertexStream stream, const auto& vertices)
        {
            if (!vertices.empty())
                gpuMesh.streams[static_cast<size_t>(stream)] = CreateVertexBuffer(device, vertices);
        };
        createStream(VertexStream::Position, mesh.positions);
        createStream(VertexStream::NormalTangent, mesh.normalTangents);
        createStream(VertexStream::PrimaryTexCoord, mesh.primaryTexCoords);
        createStream(VertexStream::Color, mesh.colors);

        // Index Buffer を作成
        const auto indices = std::as_bytes(std::span(mesh.indices));
        gpuMesh.indexBuffer = CreateBuffer(device, indices, D3D12_RESOURCE_STATE_INDEX_BUFFER);
        gpuMesh.indexView = { gpuMesh.indexBuffer->GetGPUVirtualAddress(), static_cast<UINT>(indices.size()), DXGI_FORMAT_R32_UINT };

        // CPU Mesh と同じ描画範囲を GPU Mesh に保持。SubMesh 未指定時は Slot 0 にまとめる
        gpuMesh.subMeshes.resize(mesh.GetSubMeshCount());
        for (std::size_t index = 0; index < gpuMesh.subMeshes.size(); ++index)
            mesh.GetSubMesh(index, gpuMesh.subMeshes[index]);
#if HESTIA_PROFILE_COUNTERS
        gpuMesh.subMeshUniqueVertexCounts = CountSubMeshVertices(mesh);
#endif
        gpuMesh.handleIndex = handle.index;
        m_gpuMeshes.Register(handle, std::move(gpuMesh));
    }

    void DX12Resources::UploadTexture(DX12Device& device, DX12Descriptors& descriptors, AssetHandle<Texture> handle,
        const TextureDesc& desc, const void* pixels, size_t rowPitch, size_t slicePitch)
    {
        m_gpuTextures.Register(handle, CreateTexture(device, descriptors, desc, pixels, rowPitch, slicePitch));
    }

#if HESTIA_PROFILE_COUNTERS
    std::vector<std::uint32_t> DX12Resources::CountSubMeshVertices(const Mesh& mesh)
    {
        const auto count = mesh.GetSubMeshCount();
        std::vector<std::uint32_t> result(count);

        // 最後に頂点を数えた範囲を記録し、範囲ごとに作業配列を初期化せずに重複を除く
        std::vector<std::size_t> lastRange(mesh.positions.size(), count);
        for (std::size_t range = 0; range < count; ++range)
        {
            SubMesh subMesh{};
            mesh.GetSubMesh(range, subMesh);
            for (const auto vertex : std::span(mesh.indices).subspan(subMesh.firstIndex, subMesh.indexCount))
            {
                if (lastRange[vertex] != range)
                {
                    lastRange[vertex] = range;
                    ++result[range];
                }
            }
        }
        return result;
    }
#endif
}
