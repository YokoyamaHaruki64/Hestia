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
#include <limits>

namespace Hestia
{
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
        if (!m_gpuMaterials.Get(data.handle))
            m_gpuMaterials.Register(data.handle, {});
        auto* entry = m_gpuMaterials.Get(data.handle);
        entry->shader = data.shader;
        entry->handleIndex = data.handle.index;
        entry->constantBuffer = data.constantBuffer;

        // MaterialShader が検証済みの配置へ永続 SRV インデックスを書き込む
        WriteTextureIndices(entry->constantBuffer, data.textures);
    }

    void DX12Resources::WriteTextureIndices(std::span<std::byte> constants, std::span<const MaterialTextureSync> textures) const
    {
        for (const auto& texture : textures)
        {
            const auto srvIndex = ResolveTextureIndex(texture.handle, texture.blackFallback ? m_blackTexture : m_whiteTexture);
            std::memcpy(constants.data() + texture.offset, &srvIndex, sizeof(srvIndex));
        }
    }

    std::vector<std::byte> DX12Resources::ResolveConstants(const PackedProperties& properties) const
    {
        auto constants = properties.constants;
        WriteTextureIndices(constants, properties.textures);
        return constants;
    }

    const DXMaterial* DX12Resources::GetMaterial(const Material* material) const
    {
        // Handle は登録後に変わらないので、レンダースレッドからも読める
        return material ? GetMaterial(material->GetHandle()) : nullptr;
    }

    MaterialSyncData DX12Resources::BuildMaterialSyncData(const Material& material)
    {
        MaterialSyncData data{};
        data.handle = material.GetHandle();
        data.shader = material.GetShader();
        // 数値のパック済みデータと、Shader が実際に参照する Texture の Handle を転送する
        const auto bytes = material.GetConstantBuffer();
        data.constantBuffer.assign(bytes.begin(), bytes.end());
        if (data.shader)
        {
            for (const auto& property : data.shader->GetProperties())
            {
                if (property.offset != UINT32_MAX &&
                    std::holds_alternative<AssetHandle<Texture>>(property.defaultValue))
                    data.textures.push_back({ property.offset,
                        material.GetPropertyOr<AssetHandle<Texture>>(Material::MakePropertyID(property.name)),
                        property.blackFallback });
            }
        }
        return data;
    }

    void DX12Resources::Update(const DX12Device& device)
    {
        auto* fence = device.GetFence();
        if (!fence)
            return;
        const auto completedValue = fence->GetCompletedValue();

        // 同じ Queue で送った転送の完了順に Upload Resource を解放する。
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
        m_defaultStreamCapacities.fill(0);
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

    bool DX12Resources::UploadBufferToDefault(
        DX12Device& device, 
        const void* data,
        size_t byteSize,
        D3D12_RESOURCE_STATES finalState,
        ComPtr<ID3D12Resource>& resource)
    {
        if (!device.GetDevice() || !device.GetQueue() || !device.GetFence() || !data || byteSize == 0)
            return false;

        // Default Heap と転送用 Upload Heap を作成
        D3D12_HEAP_PROPERTIES defaultHeap{};
        defaultHeap.Type = D3D12_HEAP_TYPE_DEFAULT;
        const auto bufferDesc = CD3DX12_RESOURCE_DESC::Buffer(static_cast<UINT64>(byteSize));
        resource.Reset();

        CheckDX12Result(device.GetDevice()->CreateCommittedResource(&defaultHeap, D3D12_HEAP_FLAG_NONE, &bufferDesc,
            D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(resource.GetAddressOf())),
            "Failed to create default buffer.");

        D3D12_HEAP_PROPERTIES uploadHeap{};
        uploadHeap.Type = D3D12_HEAP_TYPE_UPLOAD;
        ComPtr<ID3D12Resource> uploadResource;
        CheckDX12Result(device.GetDevice()->CreateCommittedResource(&uploadHeap, D3D12_HEAP_FLAG_NONE, &bufferDesc,
            D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(uploadResource.GetAddressOf())),
            "Failed to create buffer upload resource.");

        void* mappedData = nullptr;
        CheckDX12Result(uploadResource->Map(0, nullptr, &mappedData), "Failed to map buffer upload resource.");

        // 呼び出し元のデータを Upload Resource へコピー
        memcpy(mappedData, data, byteSize);
        uploadResource->Unmap(0, nullptr);

        // 今回の送信にまとめる記録先へ、CopyBufferRegion で Default Heap へのコピーを記録する
        auto* commandList = BeginUploadRecording(device);
        commandList->CopyBufferRegion(resource.Get(), 0, uploadResource.Get(), 0, byteSize);
        if (finalState != D3D12_RESOURCE_STATE_COPY_DEST)
        {
            const auto barrier = CD3DX12_RESOURCE_BARRIER::Transition(
                resource.Get(), D3D12_RESOURCE_STATE_COPY_DEST, finalState);
            commandList->ResourceBarrier(1, &barrier);
        }

        KeepUntilUploaded(uploadResource, resource);
        return true;
    }

    bool DX12Resources::CreateVertexStreamBuffer(
        DX12Device& device, 
        VertexStream stream,
        const void* data,
        size_t vertexCount,
        DXVertexBuffer& result)
    {
        if (!data || vertexCount == 0)
            return false;

        // Stream の頂点型からストライドを決める
        size_t stride = 0;
        switch (stream)
        {
        case VertexStream::Position:
            stride = sizeof(PositionVertex);
            break;
        case VertexStream::NormalTangent:
            stride = sizeof(NormalTangentVertex);
            break;
        case VertexStream::PrimaryTexCoord:
            stride = sizeof(PrimaryTexCoordVertex);
            break;
        case VertexStream::Color:
            stride = sizeof(ColorVertex);
            break;
        case VertexStream::Count:
            return false;
        }

        // View の SizeInBytes は UINT なので、収まらないサイズは作成しない
        if (stride == 0 || vertexCount > std::numeric_limits<UINT>::max() / stride)
            return false;

        const size_t byteSize = stride * vertexCount;
        if (!UploadBufferToDefault(device, 
            data,
            byteSize,
            D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER,
            result.resource))
            return false;

        result.view.BufferLocation = result.resource->GetGPUVirtualAddress();
        result.view.SizeInBytes = static_cast<UINT>(byteSize);
        result.view.StrideInBytes = static_cast<UINT>(stride);
        return true;
    }

    bool DX12Resources::CreateIndexBuffer(
        DX12Device& device, 
        const uint32_t* indices,
        size_t indexCount,
        ComPtr<ID3D12Resource>& indexBuffer,
        D3D12_INDEX_BUFFER_VIEW& indexBufferView)
    {
        if (!indices || indexCount == 0 ||
            indexCount > std::numeric_limits<UINT>::max() / sizeof(uint32_t))
            return false;

        const size_t byteSize = sizeof(uint32_t) * indexCount;
        if (!UploadBufferToDefault(device, 
            indices,
            byteSize,
            D3D12_RESOURCE_STATE_INDEX_BUFFER,
            indexBuffer))
            return false;

        indexBufferView.BufferLocation = indexBuffer->GetGPUVirtualAddress();
        indexBufferView.SizeInBytes = static_cast<UINT>(byteSize);
        indexBufferView.Format = DXGI_FORMAT_R32_UINT;
        return true;
    }

    bool DX12Resources::EnsureDefaultStreamBuffers(DX12Device& device, size_t vertexCount)
    {
        if (vertexCount == 0 ||
            vertexCount > std::numeric_limits<UINT>::max() / sizeof(NormalTangentVertex) ||
            vertexCount > std::numeric_limits<UINT>::max() / sizeof(PrimaryTexCoordVertex) ||
            vertexCount > std::numeric_limits<UINT>::max() / sizeof(ColorVertex))
            return false;

        // Stream ごとに、容量不足か未作成のときだけ既定値で埋めたバッファへ作り直す
        const auto ensure = [&]<class Vertex>(VertexStream stream, const Vertex& value)
        {
            const size_t index = static_cast<size_t>(stream);
            if (m_defaultStreamCapacities[index] >= vertexCount && m_defaultStreamBuffers[index].resource)
                return true;

            const std::vector<Vertex> vertices(vertexCount, value);
            DXVertexBuffer buffer;
            if (!CreateVertexStreamBuffer(device, stream, vertices.data(), vertexCount, buffer))
                return false;
            // 旧バッファは送信済みの描画が参照し得るため、Fence 完了まで保持してから解放する
            RetireResource(device, std::move(m_defaultStreamBuffers[index].resource));
            m_defaultStreamBuffers[index] = std::move(buffer);
            m_defaultStreamCapacities[index] = vertexCount;
            return true;
        };

        // 法線・接線と UV は各型の既定値、頂点カラーは白で補う
        return ensure(VertexStream::NormalTangent, NormalTangentVertex{}) &&
            ensure(VertexStream::PrimaryTexCoord, PrimaryTexCoordVertex{}) &&
            ensure(VertexStream::Color, ColorVertex{ { 1.0f, 1.0f, 1.0f, 1.0f } });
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

    void DX12Resources::RetireResource(const DX12Device& device, ComPtr<ID3D12Resource> resource)
    {
        // 最後に発行した Fence が完了済みなら GPU は参照していないため、この場で解放する
        if (!resource || !device.GetQueue() || !device.GetFence() || device.LastFenceValue() == 0 ||
            device.GetFence()->GetCompletedValue() >= device.LastFenceValue())
            return;

        m_waitingResources.push({ std::move(resource), device.LastFenceValue() });
    }

    bool DX12Resources::UploadTextureResource(
        DX12Device& device, DX12Descriptors& descriptors, 
        DXTexture& texture,
        const TextureDesc& desc,
        const void* pixels,
        size_t rowPitch,
        size_t slicePitch)
    {
        if (!device.GetDevice() || !device.GetQueue() || !device.GetFence() || !pixels)
            return false;

        // Format と Pitch を確認
        DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
        switch (desc.format)
        {
        case TextureFormat::RGBA8Unorm:
            format = DXGI_FORMAT_R8G8B8A8_UNORM;
            break;
        case TextureFormat::RGBA8Srgb:
            format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
            break;
        default:
            return false;
        }

        if (desc.width > std::numeric_limits<size_t>::max() / 4)
            return false;

        const size_t minimumRowPitch = static_cast<size_t>(desc.width) * 4;
        if (rowPitch < minimumRowPitch || rowPitch > static_cast<size_t>(std::numeric_limits<LONG_PTR>::max()) ||
            desc.height > std::numeric_limits<size_t>::max() / rowPitch)
            return false;

        const size_t minimumSlicePitch = rowPitch * static_cast<size_t>(desc.height);
        if (slicePitch < minimumSlicePitch ||
            slicePitch > static_cast<size_t>(std::numeric_limits<LONG_PTR>::max()))
            return false;

        // Default Heap Texture を作成。転送するのは先頭の Mip だけのため、Mip は 1 つで作る（TextureDesc::IsValid も 1 Mip に限る）
        assert(desc.mipLevels == 1);
        const auto textureDesc = CD3DX12_RESOURCE_DESC::Tex2D(format, desc.width, desc.height, 1, 1);
        D3D12_HEAP_PROPERTIES defaultHeap{};
        defaultHeap.Type = D3D12_HEAP_TYPE_DEFAULT;
        texture.resource.Reset();

        CheckDX12Result(device.GetDevice()->CreateCommittedResource(&defaultHeap, D3D12_HEAP_FLAG_NONE, &textureDesc,
            D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(texture.resource.GetAddressOf())),
            "Failed to create texture resource.");

        // CPU 画素を Upload Resource 経由で Default Texture へ転送
        // 転送するのは subresource 0（先頭の mip）だけ
        const UINT64 uploadBufferSize = GetRequiredIntermediateSize(texture.resource.Get(), 0, 1);
        if (uploadBufferSize == 0)
            return false;

        D3D12_HEAP_PROPERTIES uploadHeap{};
        uploadHeap.Type = D3D12_HEAP_TYPE_UPLOAD;
        const auto uploadDesc = CD3DX12_RESOURCE_DESC::Buffer(uploadBufferSize);
        ComPtr<ID3D12Resource> uploadResource;
        CheckDX12Result(device.GetDevice()->CreateCommittedResource(&uploadHeap, D3D12_HEAP_FLAG_NONE, &uploadDesc,
            D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(uploadResource.GetAddressOf())),
            "Failed to create texture upload resource.");

        // 今回の送信にまとめる記録先へ、画素のコピーを記録する
        auto* commandList = BeginUploadRecording(device);

        D3D12_SUBRESOURCE_DATA subresource{};
        subresource.pData = pixels;
        subresource.RowPitch = static_cast<LONG_PTR>(rowPitch);
        subresource.SlicePitch = static_cast<LONG_PTR>(slicePitch);
        const UINT64 copiedBytes = UpdateSubresources(
            commandList,
            texture.resource.Get(),
            uploadResource.Get(),
            0,
            0,
            1,
            &subresource);
        // 0 は記録の前に失敗したことを表す。同じ送信の他の転送はそのまま続ける
        if (copiedBytes == 0)
            return false;

        const auto barrier = CD3DX12_RESOURCE_BARRIER::Transition(
            texture.resource.Get(),
            D3D12_RESOURCE_STATE_COPY_DEST,
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        commandList->ResourceBarrier(1, &barrier);
        KeepUntilUploaded(uploadResource, texture.resource);

        // 転送を記録した Texture に SRV を割り当てる。描画は同じ Queue で送信の後に実行される
        D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
        srvDesc.Format = format;
        srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srvDesc.Texture2D.MostDetailedMip = 0;
        srvDesc.Texture2D.MipLevels = 1;
        descriptors.CreateShaderResourceView(device.GetDevice(), texture.resource.Get(), texture.srvIndex, &srvDesc);
        return true;
    }

    void DX12Resources::CreateDefaultTextures(DX12Device& device, DX12Descriptors& descriptors)
    {
        TextureDesc desc;
        desc.width = 1;
        desc.height = 1;
        desc.mipLevels = 1;
        desc.format = TextureFormat::RGBA8Unorm;
        constexpr std::array<uint8_t, 4> white{ 255, 255, 255, 255 };
        // 画面用のテクスチャの代わりにもなるので、a が割合を表すものを読んでも「値がない」になるよう 0 にする
        constexpr std::array<uint8_t, 4> black{};
        if (!UploadTextureResource(device, descriptors, m_whiteTexture, desc, white.data(), white.size(), white.size()) ||
            !UploadTextureResource(device, descriptors, m_blackTexture, desc, black.data(), black.size(), black.size()))
            Logger::Fatal("Failed to create the default textures.");
    }

    bool DX12Resources::UploadMesh(DX12Device& device, AssetHandle<Mesh> handle, const Mesh& mesh)
    {
        // Mesh 自身の Handle と世代が一致し、まだ登録されていない場合だけ作成する
        if (!handle.IsValid() ||
            handle.index != mesh.handle.index ||
            handle.generation != mesh.handle.generation ||
            !mesh.IsValid() || !m_gpuMeshes.CanRegister(handle))
            return false;

        DXMesh gpuMesh;
        if (!CreateMesh(device, mesh, gpuMesh))
            return false;

        // 並べ替えのキーの幅に収まることを、登録のときに 1 回だけ確かめる
        if (handle.index >= (1u << SortKey::INDEX_BITS) || gpuMesh.subMeshes.size() > (1u << SortKey::SUB_MESH_BITS))
            Logger::Fatal("Mesh index or SubMesh count exceeds the sort key range.");
        gpuMesh.handleIndex = handle.index;

        return m_gpuMeshes.Register(handle, std::move(gpuMesh));
    }

    bool DX12Resources::UploadTexture(
        DX12Device& device, DX12Descriptors& descriptors, 
        AssetHandle<Texture> handle,
        const TextureDesc& desc,
        const void* pixels,
        size_t rowPitch,
        size_t slicePitch)
    {
        if (!handle.IsValid() || !desc.IsValid() ||
            !pixels || !m_gpuTextures.CanRegister(handle))
            return false;

        DXTexture gpuTexture;
        if (!UploadTextureResource(device, descriptors, gpuTexture, desc, pixels, rowPitch, slicePitch))
            return false;

        return m_gpuTextures.Register(handle, std::move(gpuTexture));
    }

    bool DX12Resources::CreateMesh(DX12Device& device, const Mesh& mesh, DXMesh& result)
    {
        // 必須 Position と存在する Optional Stream を作成
        const size_t vertexCount = mesh.positions.size();
        result = {};
        if (!EnsureDefaultStreamBuffers(device, vertexCount))
            return false;

        const size_t positionIndex = static_cast<size_t>(VertexStream::Position);
        if (!CreateVertexStreamBuffer(device, 
            VertexStream::Position,
            mesh.positions.data(),
            vertexCount,
            result.streams[positionIndex]))
            return false;

        // 存在する任意 Stream だけを作成し、ない Stream は描画時に既定値バッファで補う
        const auto createOptional = [&](VertexStream stream, const auto& vertices)
        {
            return vertices.empty() || CreateVertexStreamBuffer(device, stream, vertices.data(), vertices.size(),
                result.streams[static_cast<size_t>(stream)]);
        };
        if (!createOptional(VertexStream::NormalTangent, mesh.normalTangents) ||
            !createOptional(VertexStream::PrimaryTexCoord, mesh.primaryTexCoords) ||
            !createOptional(VertexStream::Color, mesh.colors))
            return false;

        // Index Buffer を作成
        if (!CreateIndexBuffer(device, 
            mesh.indices.data(),
            mesh.indices.size(),
            result.indexBuffer,
            result.indexView))
            return false;

        // CPU Mesh と同じ描画範囲を GPU Mesh に保持。SubMesh 未指定時は Slot 0 にまとめる
        result.subMeshes.resize(mesh.GetSubMeshCount());
        for (std::size_t index = 0; index < result.subMeshes.size(); ++index)
            mesh.GetSubMesh(index, result.subMeshes[index]);
#if HESTIA_PROFILE_COUNTERS
        result.subMeshUniqueVertexCounts = CountSubMeshVertices(mesh);
#endif
        return true;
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
