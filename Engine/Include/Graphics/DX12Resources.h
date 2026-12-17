/*=============================================================================

 File   : DX12Resources.h
 Desc   : GPU Asset、代替バッファと転送の寿命を管理する。

------------------------------------------------------------------------------

 Date   : 2026/11/07
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _DX12_RESOURCES_H_
#define _DX12_RESOURCES_H_

#include "Graphics/DX12Object.h"
#include "Graphics/GPUResourceStorage.h"
#include "Profiler/ProfilerTypes.h"
#include <array>
#include <cstddef>
#include <memory>
#include <queue>
#include <unordered_map>
#include <vector>

namespace Hestia
{
    class DX12Device;
    class DX12Descriptors;

    /// @brief CPU Asset を GPU へ登録し、転送中の資源をフェンス完了まで保持する。
    class DX12Resources
    {
    public:
        bool Initialize(ID3D12Device* device);
        void Update(const DX12Device& device);
        void Finalize();
        bool CreateWhiteTexture(DX12Device& device, DX12Descriptors& descriptors);
        bool CreateBlackTexture(DX12Device& device, DX12Descriptors& descriptors);
        bool UploadMesh(DX12Device& device, AssetHandle<Mesh> handle, const Mesh& mesh);
        bool UploadTexture(DX12Device& device, DX12Descriptors& descriptors, AssetHandle<Texture> handle,
            const TextureDesc& desc, const void* pixels, size_t rowPitch, size_t slicePitch);
        const DXMesh* GetMesh(AssetHandle<Mesh> handle) const { return m_gpuMeshes.Get(handle); }
#if HESTIA_PROFILE_COUNTERS
        /// @brief 検証済みMeshの各描画範囲について参照頂点の実数を返す
        static std::vector<std::uint32_t> CountSubMeshVertices(const Mesh& mesh);
#endif
        const DXTexture* GetTexture(AssetHandle<Texture> handle) const { return m_gpuTextures.Get(handle); }
        /// @brief 解決済み Texture の SRV インデックスを取得し、未解決時は fallback を使用する
        uint32_t ResolveTextureIndex(AssetHandle<Texture> handle, const DXTexture& fallback) const;
        void SyncMaterial(const MaterialSyncData& data);
        const DXMaterial* GetMaterial(const Material* key) const;
        static MaterialSyncData BuildMaterialSyncData(const Material& material);
        const DXTexture& WhiteTexture() const { return m_whiteTexture; }
        const DXTexture& BlackTexture() const { return m_blackTexture; }
        const DXVertexBuffer& GetVertexBuffer(const DXMesh& mesh, VertexStream stream) const;

#if HESTIA_PROFILER_ENABLED
        /// @brief 登録済みAssetと転送完了を待つUpload Bufferの統計を設定する
        void GatherMemoryStats(MemoryStats& stats) const;
#endif

    private:
        struct WaitingResource
        {
            ComPtr<ID3D12Resource> resource;
            uint64_t fenceValue;
#if HESTIA_PROFILER_ENABLED
            std::uint64_t m_uploadBytes = 0;
#endif
        };

        // Mesh と Texture のアップロードで共有する記録資源。
        class UploadContextPool
        {
        private:
            struct UploadContext
            {
                ComPtr<ID3D12CommandAllocator> allocator;
                ComPtr<ID3D12GraphicsCommandList> commandList;

                UINT64 fenceValue = 0;

                bool isFree{ true };
            };

            ComPtr<ID3D12Device> m_Device;
            static constexpr int INITIAL_CONTEXT_COUNT = 16; // 初期コンテキスト数

            std::vector<UploadContext> contexts;
            bool CreateUploadContext(UploadContext& context);

        public:
            bool Initialize(ComPtr<ID3D12Device> device);
            void Finalize();
            // 完了した転送の Allocator と CommandList だけを再利用する。
            void ReleaseContext(UINT64 completedFenceValue);
            bool GetFreeIndex(std::size_t& outIndex);
            ComPtr<ID3D12GraphicsCommandList> GetResetCommandList(std::size_t index, UINT64 fenceValue);
        };

        DXTexture m_whiteTexture; // Material の Texture が未設定の場合に使う白 Texture
        DXTexture m_blackTexture; // System Texture が未設定の場合に使う黒 Texture
        GPUResourceStorage<Mesh, DXMesh> m_gpuMeshes;
        GPUResourceStorage<Texture, DXTexture> m_gpuTextures;
        std::unordered_map<const Material*, std::unique_ptr<DXMaterial>> m_gpuMaterials;
        std::array<DXVertexBuffer, static_cast<size_t>(VertexStream::Count)> m_defaultStreamBuffers;
        std::array<size_t, static_cast<size_t>(VertexStream::Count)> m_defaultStreamCapacities{};
        UploadContextPool m_UploadContextPool;
        std::queue<WaitingResource> m_WaitingResources;
#if HESTIA_PROFILER_ENABLED
        std::uint64_t m_waitingUploadBytes = 0;
#endif
        std::vector<DXTexture> m_SystemTextures;

        bool CreateMesh(DX12Device& device, const Mesh& mesh, DXMesh& result);
        bool EnsureDefaultStreamBuffers(DX12Device& device, size_t vertexCount);
        bool CreateVertexStreamBuffer(
            DX12Device& device, 
            VertexStream stream,
            const void* data,
            size_t vertexCount,
            DXVertexBuffer& result);
        bool CreateIndexBuffer(
            DX12Device& device, 
            const uint32_t* indices,
            size_t indexCount,
            ComPtr<ID3D12Resource>& indexBuffer,
            D3D12_INDEX_BUFFER_VIEW& indexBufferView);
        bool UploadBufferToDefault(
            DX12Device& device, 
            const void* data,
            size_t byteSize,
            D3D12_RESOURCE_STATES finalState,
            ComPtr<ID3D12Resource>& resource);
        void RetireResource(const DX12Device& device, ComPtr<ID3D12Resource> resource);
        bool UploadTextureResource(
            DX12Device& device, DX12Descriptors& descriptors, 
            DXTexture& texture,
            const TextureDesc& desc,
            const void* pixels,
            size_t rowPitch,
            size_t slicePitch);
    };
}

#endif // _DX12_RESOURCES_H_
