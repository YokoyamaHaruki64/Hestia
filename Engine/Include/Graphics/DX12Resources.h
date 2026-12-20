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
        void Initialize(ID3D12Device* device);
        void Update(const DX12Device& device);
        void Finalize();
        /// @brief 未設定の Texture を補う 1x1 の白・黒 Texture を作成する。失敗は Fatal
        void CreateDefaultTextures(DX12Device& device, DX12Descriptors& descriptors);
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
        // 転送が終わるまで解放できない Resource と、解放可能になる Fence 値の組
        struct WaitingResource
        {
            ComPtr<ID3D12Resource> resource;
            uint64_t fenceValue;
#if HESTIA_PROFILER_ENABLED
            std::uint64_t uploadBytes = 0;              // Upload 用 Resource の場合だけ統計に計上するバイト数
#endif
        };

        // Mesh と Texture のアップロードで共有する記録資源。
        class UploadContextPool
        {
        private:
            // 転送 1 回分の記録先
            struct UploadContext
            {
                ComPtr<ID3D12CommandAllocator> allocator;
                ComPtr<ID3D12GraphicsCommandList> commandList;

                UINT64 fenceValue = 0;                  // この値の完了後に Allocator を再利用できる

                bool isFree{ true };                    // Reset 後に false、fenceValue の完了で true に戻す
            };

            ComPtr<ID3D12Device> m_device;
            static constexpr int INITIAL_CONTEXT_COUNT = 16; // 初期コンテキスト数

            std::vector<UploadContext> m_contexts;        // 空きがなければ末尾へ追加し、縮小はしない
            // 閉じた状態の Allocator と CommandList を 1 組作成する
            void CreateUploadContext(UploadContext& context);

        public:
            void Initialize(ComPtr<ID3D12Device> device);
            void Finalize();
            // 完了した転送の Allocator と CommandList だけを再利用する。
            void ReleaseContext(UINT64 completedFenceValue);
            // 空きコンテキストの添字を返す。空きがなければ追加する
            std::size_t GetFreeIndex();
            // Allocator と CommandList を Reset し、fenceValue の完了まで使用中にする。D3D12 の失敗は Fatal
            ComPtr<ID3D12GraphicsCommandList> GetResetCommandList(std::size_t index, UINT64 fenceValue);
        };

        DXTexture m_whiteTexture; // Material の Texture が未設定の場合に使う白 Texture
        DXTexture m_blackTexture; // System Texture が未設定の場合に使う黒 Texture
        GPUResourceStorage<Mesh, DXMesh> m_gpuMeshes;
        GPUResourceStorage<Texture, DXTexture> m_gpuTextures;
        std::unordered_map<const Material*, std::unique_ptr<DXMaterial>> m_gpuMaterials; // キーは AssetSystem 所有の Material。レンダースレッドは値を読まない
        std::array<DXVertexBuffer, static_cast<size_t>(VertexStream::Count)> m_defaultStreamBuffers; // Mesh にない Stream を補う共用の既定値
        std::array<size_t, static_cast<size_t>(VertexStream::Count)> m_defaultStreamCapacities{};   // 既定値バッファの頂点数。より大きな Mesh で作り直す
        UploadContextPool m_uploadContextPool;
        std::queue<WaitingResource> m_waitingResources; // 同じ Queue の送信順なので Fence 値は先頭ほど小さい
#if HESTIA_PROFILER_ENABLED
        std::uint64_t m_waitingUploadBytes = 0;
#endif

        // 必須の Position、存在する任意 Stream、Index と SubMesh 範囲から GPU Mesh を作る
        bool CreateMesh(DX12Device& device, const Mesh& mesh, DXMesh& result);
        // 任意 Stream の既定値バッファを vertexCount 以上の容量に揃える
        bool EnsureDefaultStreamBuffers(DX12Device& device, size_t vertexCount);
        // Stream の頂点形式に応じたストライドで Vertex Buffer を作成する
        bool CreateVertexStreamBuffer(
            DX12Device& device, 
            VertexStream stream,
            const void* data,
            size_t vertexCount,
            DXVertexBuffer& result);
        // 32 ビット Index Buffer を作成する
        bool CreateIndexBuffer(
            DX12Device& device, 
            const uint32_t* indices,
            size_t indexCount,
            ComPtr<ID3D12Resource>& indexBuffer,
            D3D12_INDEX_BUFFER_VIEW& indexBufferView);
        // Upload 経由で Default Heap Buffer へ転送し、完了 Fence まで両 Resource を保持する
        bool UploadBufferToDefault(
            DX12Device& device, 
            const void* data,
            size_t byteSize,
            D3D12_RESOURCE_STATES finalState,
            ComPtr<ID3D12Resource>& resource);
        // 記録済みの転送を送信し、完了 Fence まで転送元と転送先を保持する
        void SubmitUpload(DX12Device& device, ID3D12GraphicsCommandList* commandList, UINT64 fenceValue,
            ComPtr<ID3D12Resource> upload, ComPtr<ID3D12Resource> destination);
        // 送信済みの描画が参照し得る Resource を、最後の Fence 完了まで保持する
        void RetireResource(const DX12Device& device, ComPtr<ID3D12Resource> resource);
        // RGBA8 Texture を作成して画素を転送し、成功時に SRV を割り当てる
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
