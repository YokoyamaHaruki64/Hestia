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
#include "D3DX12/d3dx12.h"

#include <cstring>
#include <limits>

namespace Hestia
{
    bool DX12Resources::Initialize(ID3D12Device* device)
    {
        return m_uploadContextPool.Initialize(device);
    }

    uint32_t DX12Resources::ResolveTextureIndex(AssetHandle<Texture> handle, const DXTexture& fallback) const
    {
        const auto* texture = GetTexture(handle);
        return texture ? texture->srvIndex : fallback.srvIndex;
    }

    void DX12Resources::SyncMaterial(const MaterialSyncData& data)
    {
        if (!data.key)
            return;

        // 再同期では既存の DXMaterial を上書きし、RenderWorld が借用するアドレスを保つ
        auto& entry = m_gpuMaterials[data.key];
        if (!entry)
            entry = std::make_unique<DXMaterial>();

        entry->shader = data.shader;
        entry->sortIndex = data.sortIndex;
        entry->constantBuffer = data.constantBuffer;

        // MaterialShader が検証済みの配置へ永続 SRV インデックスを書き込む
        for (const auto& texture : data.textures)
        {
            const auto srvIndex = ResolveTextureIndex(texture.handle, m_whiteTexture);
            std::memcpy(entry->constantBuffer.data() + texture.offset, &srvIndex, sizeof(srvIndex));
        }
    }

    const DXMaterial* DX12Resources::GetMaterial(const Material* key) const
    {
        if (!key)
            return nullptr;

        const auto found = m_gpuMaterials.find(key);
        return found != m_gpuMaterials.end() ? found->second.get() : nullptr;
    }

    MaterialSyncData DX12Resources::BuildMaterialSyncData(const Material& material)
    {
        MaterialSyncData data{};
        data.key = &material;
        data.shader = material.GetShader();
        data.sortIndex = material.GetHandle().index;
        // 数値のパック済みデータと、Shader が実際に参照する Texture の Handle を転送する
        const auto bytes = material.GetConstantBuffer();
        data.constantBuffer.assign(bytes.begin(), bytes.end());
        if (data.shader)
        {
            for (const auto& property : data.shader->GetProperties())
            {
                if (property.offset != UINT32_MAX &&
                    std::holds_alternative<AssetHandle<Texture>>(property.defaultValue))
                    data.textures.push_back({ property.offset, material.GetTexture(property.name) });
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

        m_uploadContextPool.ReleaseContext(completedValue);
    }

    void DX12Resources::Finalize()
    {
        // GPU の完了後に登録済み Asset と代替資源をまとめて解放する。
        m_gpuMeshes.Clear();
        m_gpuTextures.Clear();
        m_gpuMaterials.clear();
        m_defaultStreamBuffers = {};
        m_defaultStreamCapacities.fill(0);
        m_whiteTexture = {};
        m_blackTexture = {};
        while (!m_waitingResources.empty())
            m_waitingResources.pop();
        m_uploadContextPool.Finalize();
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
        stats.gpuMaterialCount = m_gpuMaterials.size();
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

        HRESULT hr = device.GetDevice()->CreateCommittedResource(
            &defaultHeap,
            D3D12_HEAP_FLAG_NONE,
            &bufferDesc,
            D3D12_RESOURCE_STATE_COPY_DEST,
            nullptr,
            IID_PPV_ARGS(resource.GetAddressOf()));

        if (!CheckDX12Result(hr, L"Failed to create default buffer."))
            return false;

        D3D12_HEAP_PROPERTIES uploadHeap{};
        uploadHeap.Type = D3D12_HEAP_TYPE_UPLOAD;
        ComPtr<ID3D12Resource> uploadResource;
        hr = device.GetDevice()->CreateCommittedResource(
            &uploadHeap,
            D3D12_HEAP_FLAG_NONE,
            &bufferDesc,
            D3D12_RESOURCE_STATE_GENERIC_READ,
            nullptr,
            IID_PPV_ARGS(uploadResource.GetAddressOf()));
        if (!CheckDX12Result(hr, L"Failed to create buffer upload resource."))
            return false;

        void* mappedData = nullptr;
        hr = uploadResource->Map(0, nullptr, &mappedData);
        if (!CheckDX12Result(hr, L"Failed to map buffer upload resource."))
            return false;

        // 呼び出し元のデータを Upload Resource へコピー
        memcpy(mappedData, data, byteSize);
        uploadResource->Unmap(0, nullptr);

        // 同じ Queue へ転送を記録する。Allocator の使用期間をフェンス番号に対応付ける。
        std::size_t contextIndex = 0;
        if (!m_uploadContextPool.GetFreeIndex(contextIndex))
            return false;

        const UINT64 fenceValue = device.NextFenceValue();
        auto commandList = m_uploadContextPool.GetResetCommandList(contextIndex, fenceValue);
        if (!commandList)
            return false;

        // CopyBufferRegionで Default Heap へコピー
        commandList->CopyBufferRegion(resource.Get(), 0, uploadResource.Get(), 0, byteSize);
        if (finalState != D3D12_RESOURCE_STATE_COPY_DEST)
        {
            const auto barrier = CD3DX12_RESOURCE_BARRIER::Transition(
                resource.Get(), D3D12_RESOURCE_STATE_COPY_DEST, finalState);
            commandList->ResourceBarrier(1, &barrier);
        }

        return SubmitUpload(device, commandList.Get(), fenceValue, uploadResource, resource);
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

    bool DX12Resources::SubmitUpload(DX12Device& device, ID3D12GraphicsCommandList* commandList, UINT64 fenceValue,
        ComPtr<ID3D12Resource> upload, ComPtr<ID3D12Resource> destination)
    {
        if (!CheckDX12Result(commandList->Close(), L"Failed to close upload command list."))
            return false;

        ID3D12CommandList* commandLists[] = { commandList };
        device.GetQueue()->ExecuteCommandLists(1, commandLists);

        // Copy 完了 Fence まで両 Resource を保持し、Upload 側だけを統計に計上する
#if HESTIA_PROFILER_ENABLED
        const auto uploadBytes = upload->GetDesc().Width;
        m_waitingUploadBytes += uploadBytes;
        m_waitingResources.push({ std::move(upload), fenceValue, uploadBytes });
#else
        m_waitingResources.push({ std::move(upload), fenceValue });
#endif
        m_waitingResources.push({ std::move(destination), fenceValue });
        return CheckDX12Result(device.GetQueue()->Signal(device.GetFence(), fenceValue), L"Failed to signal upload.");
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

        // Default Heap Texture を作成
        const auto textureDesc = CD3DX12_RESOURCE_DESC::Tex2D(
            format,
            desc.width,
            desc.height,
            1,
            static_cast<UINT16>(desc.mipLevels));
        D3D12_HEAP_PROPERTIES defaultHeap{};
        defaultHeap.Type = D3D12_HEAP_TYPE_DEFAULT;
        texture.resource.Reset();

        HRESULT hr = device.GetDevice()->CreateCommittedResource(
            &defaultHeap,
            D3D12_HEAP_FLAG_NONE,
            &textureDesc,
            D3D12_RESOURCE_STATE_COPY_DEST,
            nullptr,
            IID_PPV_ARGS(texture.resource.GetAddressOf()));
        if (!CheckDX12Result(hr, L"Failed to create texture resource."))
            return false;

        // CPU 画素を Upload Resource 経由で Default Texture へ転送
        // 転送するのは subresource 0（先頭の mip）だけ
        const UINT64 uploadBufferSize = GetRequiredIntermediateSize(texture.resource.Get(), 0, 1);
        if (uploadBufferSize == 0)
            return false;

        D3D12_HEAP_PROPERTIES uploadHeap{};
        uploadHeap.Type = D3D12_HEAP_TYPE_UPLOAD;
        const auto uploadDesc = CD3DX12_RESOURCE_DESC::Buffer(uploadBufferSize);
        ComPtr<ID3D12Resource> uploadResource;
        hr = device.GetDevice()->CreateCommittedResource(
            &uploadHeap,
            D3D12_HEAP_FLAG_NONE,
            &uploadDesc,
            D3D12_RESOURCE_STATE_GENERIC_READ,
            nullptr,
            IID_PPV_ARGS(uploadResource.GetAddressOf()));
        if (!CheckDX12Result(hr, L"Failed to create texture upload resource."))
            return false;

        // 同じ Queue へ転送を記録し、Allocator の使用期間をフェンス番号に対応付ける
        std::size_t contextIndex = 0;
        if (!m_uploadContextPool.GetFreeIndex(contextIndex))
            return false;

        const UINT64 fenceValue = device.NextFenceValue();
        auto commandList = m_uploadContextPool.GetResetCommandList(contextIndex, fenceValue);
        if (!commandList)
            return false;

        D3D12_SUBRESOURCE_DATA subresource{};
        subresource.pData = pixels;
        subresource.RowPitch = static_cast<LONG_PTR>(rowPitch);
        subresource.SlicePitch = static_cast<LONG_PTR>(slicePitch);
        const UINT64 copiedBytes = UpdateSubresources(
            commandList.Get(),
            texture.resource.Get(),
            uploadResource.Get(),
            0,
            0,
            1,
            &subresource);
        if (copiedBytes == 0)
        {
            // 記録を送信せずに閉じ、次の Reset に備える
            commandList->Close();
            return false;
        }

        const auto barrier = CD3DX12_RESOURCE_BARRIER::Transition(
            texture.resource.Get(),
            D3D12_RESOURCE_STATE_COPY_DEST,
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        commandList->ResourceBarrier(1, &barrier);

        if (!SubmitUpload(device, commandList.Get(), fenceValue, uploadResource, texture.resource))
            return false;

        // 成功した Texture に SRV を割り当てる
        D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
        srvDesc.Format = format;
        srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srvDesc.Texture2D.MostDetailedMip = 0;
        srvDesc.Texture2D.MipLevels = desc.mipLevels;
        return descriptors.CreateShaderResourceView(device.GetDevice(), texture.resource.Get(), texture.srvIndex, &srvDesc);
    }

    bool DX12Resources::CreateDefaultTextures(DX12Device& device, DX12Descriptors& descriptors)
    {
        TextureDesc desc;
        desc.width = 1;
        desc.height = 1;
        desc.mipLevels = 1;
        desc.format = TextureFormat::RGBA8Unorm;
        constexpr std::array<uint8_t, 4> white{ 255, 255, 255, 255 };
        constexpr std::array<uint8_t, 4> black{ 0, 0, 0, 255 };
        return UploadTextureResource(device, descriptors, m_whiteTexture, desc, white.data(), white.size(), white.size()) &&
            UploadTextureResource(device, descriptors, m_blackTexture, desc, black.data(), black.size(), black.size());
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

        result.vertexCount = static_cast<uint32_t>(vertexCount);
        result.boundsCenter = mesh.boundsCenter;
        result.boundsExtents = mesh.boundsExtents;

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

    bool DX12Resources::UploadContextPool::Initialize(ComPtr<ID3D12Device> device)
    {
        m_device = device;
        m_contexts.reserve(INITIAL_CONTEXT_COUNT);

        for (int i = 0; i < INITIAL_CONTEXT_COUNT; ++i)
        {
            UploadContext context;
            if (!CreateUploadContext(context))
                return false;
            m_contexts.push_back(std::move(context));
        }
        return true;
    }

    void DX12Resources::UploadContextPool::Finalize()
    {
        m_contexts.clear();
        m_device.Reset();
    }

    void DX12Resources::UploadContextPool::ReleaseContext(UINT64 completedFenceValue)
    {
        for (auto& context : m_contexts)
        {
            if (!context.isFree && context.fenceValue <= completedFenceValue)
            {
                context.isFree = true;
            }
        }
    }

    bool DX12Resources::UploadContextPool::GetFreeIndex(std::size_t& outIndex)
    {
        for (std::size_t i = 0; i < m_contexts.size(); ++i)
        {
            if (m_contexts[i].isFree)
            {
                outIndex = i;
                return true;
            }
        }

        // 空きがなければ新しいコンテキストを末尾へ追加する
        UploadContext newContext;
        if (!CreateUploadContext(newContext))
            return false;

        m_contexts.push_back(std::move(newContext));
        outIndex = m_contexts.size() - 1;
        return true;
    }

    ComPtr<ID3D12GraphicsCommandList> DX12Resources::UploadContextPool::GetResetCommandList(std::size_t index, UINT64 fenceValue)
    {
        if (index >= m_contexts.size())
            return nullptr;

        if (FAILED(m_contexts[index].allocator->Reset()) ||
            FAILED(m_contexts[index].commandList->Reset(m_contexts[index].allocator.Get(), nullptr)))
            return nullptr;
        // fenceValue の完了を ReleaseContext が確認するまで使用中にする
        m_contexts[index].fenceValue = fenceValue;
        m_contexts[index].isFree = false;
        return m_contexts[index].commandList;
    }

    bool DX12Resources::UploadContextPool::CreateUploadContext(UploadContext& context)
    {
        // CommandAllocatorの作成
        HRESULT hr = m_device->CreateCommandAllocator(
            D3D12_COMMAND_LIST_TYPE_DIRECT,
            IID_PPV_ARGS(context.allocator.GetAddressOf()));

        if(FAILED(hr))
        {
            MessageBox(nullptr, L"Failed to UploadContext command allocator.", L"Error", MB_OK);
            return false;
        }

        // CommandListの作成
        hr = m_device->CreateCommandList(
            0,
            D3D12_COMMAND_LIST_TYPE_DIRECT,
            context.allocator.Get(),
            nullptr,
            IID_PPV_ARGS(context.commandList.GetAddressOf()));

        if (FAILED(hr))
        {
            MessageBox(nullptr, L"Failed to UploadContext command list.", L"Error", MB_OK);
            return false;
        }

        // CommandListを閉じる
        context.commandList->Close();

        return true;
    }
}
