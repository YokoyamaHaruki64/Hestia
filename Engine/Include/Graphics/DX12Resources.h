/*=============================================================================

 File   : DX12Resources.h
 Desc   : GPU Asset、代替バッファと転送の寿命を管理する。

------------------------------------------------------------------------------

 Date   : 2026/11/07
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _DX12_RESOURCES_H_
#define _DX12_RESOURCES_H_

#include "Graphics/DX12Types.h"
#include "Graphics/GPUResourceStorage.h"
#include "Profiler/ProfilerTypes.h"
#include <array>
#include <cstddef>
#include <memory>
#include <queue>
#include <span>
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
        /// @brief 記録した転送を 1 回の ExecuteCommandLists と Signal で送信する。記録がなければ何もしない
        /// @note 転送を使う描画より先に、同じ Queue へ送る
        void SubmitUploads(DX12Device& device);
        const DXMesh* GetMesh(AssetHandle<Mesh> handle) const { return m_gpuMeshes.Get(handle); }
#if HESTIA_PROFILE_COUNTERS
        /// @brief 検証済みMeshの各描画範囲について参照頂点の実数を返す
        static std::vector<std::uint32_t> CountSubMeshVertices(const Mesh& mesh);
#endif
        const DXTexture* GetTexture(AssetHandle<Texture> handle) const { return m_gpuTextures.Get(handle); }
        /// @brief 解決済み Texture の SRV インデックスを取得し、未解決時は fallback を使用する
        uint32_t ResolveTextureIndex(AssetHandle<Texture> handle, const DXTexture& fallback) const;
        /// @brief .scrsh と .litsh の値に Texture の SRV インデックスを書き込み、転送できる定数にする
        std::vector<std::byte> ResolveConstants(const PackedProperties& properties) const;
        void SyncMaterial(const MaterialSyncData& data);
        const DXMaterial* GetMaterial(AssetHandle<Material> handle) const { return m_gpuMaterials.Get(handle); }
        const DXMaterial* GetMaterial(const Material* material) const;
        /// @brief 同期済みの全 Material を順に渡す。Frame Setup で PSO と定数を解決するために使う
        template<class Function>
        void ForEachMaterial(Function&& function) const { m_gpuMaterials.ForEach(function); }
        static MaterialSyncData BuildMaterialSyncData(const Material& material);
        const DXTexture& WhiteTexture() const { return m_whiteTexture; }
        const DXTexture& BlackTexture() const { return m_blackTexture; }
        const DXVertexBuffer& GetVertexBuffer(const DXMesh& mesh, VertexStream stream) const;

#if HESTIA_PROFILER_ENABLED
        /// @brief 登録済みAssetと転送完了を待つUpload Bufferの統計を設定する
        void GatherMemoryStats(MemoryStats& stats) const;
#endif

    private:
        // Texture の SRV インデックスを、定数の決まった位置へ書き込む
        void WriteTextureIndices(std::span<std::byte> constants, std::span<const MaterialTextureSync> textures) const;

        // 転送が終わるまで解放できない Resource と、解放可能になる Fence 値の組
        struct WaitingResource
        {
            ComPtr<ID3D12Resource> resource;
            uint64_t fenceValue;
#if HESTIA_PROFILER_ENABLED
            std::uint64_t uploadBytes = 0;              // Upload 用 Resource の場合だけ統計に計上するバイト数
#endif
        };


        DXTexture m_whiteTexture; // Material の Texture が未設定の場合に使う白 Texture
        DXTexture m_blackTexture; // System Texture が未設定の場合に使う黒 Texture
        GPUResourceStorage<Mesh, DXMesh> m_gpuMeshes;
        GPUResourceStorage<Texture, DXTexture> m_gpuTextures;
        GPUResourceStorage<Material, DXMaterial> m_gpuMaterials;
        std::array<DXVertexBuffer, static_cast<size_t>(VertexStream::Count)> m_defaultStreamBuffers; // Mesh にない Stream を補う共用の既定値
        std::array<size_t, static_cast<size_t>(VertexStream::Count)> m_defaultStreamCapacities{};   // 既定値バッファの頂点数。より大きな Mesh で作り直す
        std::array<ComPtr<ID3D12CommandAllocator>, DX12_FRAME_COUNT> m_uploadAllocators; // 送信ごとに順に使う
        std::array<UINT64, DX12_FRAME_COUNT> m_uploadAllocatorFences{};    // 各 Allocator で最後に送った転送の Fence 値
        std::size_t m_uploadAllocatorIndex = 0;                             // 次の送信で使う Allocator
        ComPtr<ID3D12GraphicsCommandList> m_uploadList;                     // 1 回の送信にまとめる転送の記録先
        bool m_uploadRecording = false;                                     // m_uploadList を Reset 済みで未送信
        std::vector<WaitingResource> m_pendingUploads;                      // 記録済み・未送信の転送元と転送先。送信時に Fence 値を付ける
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
        // 転送の記録先を開いて返す。この送信で最初の記録なら、Allocator の前回の送信の完了を待ってから Reset する
        ID3D12GraphicsCommandList* BeginUploadRecording(DX12Device& device);
        // 記録した転送の転送元と転送先を、送信の Fence 完了まで保持する
        void KeepUntilUploaded(ComPtr<ID3D12Resource> upload, ComPtr<ID3D12Resource> destination);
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
