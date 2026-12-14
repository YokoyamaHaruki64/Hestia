/*=============================================================================

 File   : DX12Frames.h
 Desc   : フレームごとの記録資源と定数領域を管理する。

------------------------------------------------------------------------------

 Date   : 2026/11/07
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _DX12_FRAMES_H_
#define _DX12_FRAMES_H_

#include "Graphics/DX12Object.h"
#include "Graphics/DX12Support.h"
#include <array>
#include <span>
#include <unordered_map>
#include <vector>

namespace Hestia
{
    class DX12Device;
    class DX12Presentation;
    class DX12Descriptors;
    class DX12Pipelines;
    class DX12Resources;
    struct DXRenderTarget;
    struct RenderTimings;
    class IOverlayHook;
    enum class PrimitiveTopologyType;

    /// @brief フレームのフェンスと同じ寿命を持つコマンド記録・定数・Descriptor を保持する。
    class DX12Frames
    {
    public:
        bool CreateVisibleHeaps(ID3D12Device* device, const DX12Descriptors& descriptors);
        bool CreateCommandLists(ID3D12Device* device);
        bool CreateConstants(ID3D12Device* device);
        bool BeginDraw(DX12Device& device, const DX12Pipelines& pipelines, bool hasViews,
            float totalTime, RenderTimings* timings = nullptr);
        /// @brief 指定ビューの記録前に、そのフレームへ書き込んだカメラ定数をバインドする
        void BindCamera(D3D12_GPU_VIRTUAL_ADDRESS address);
        /// @brief 現在のビューの LightConstants を ShadowCaster と Forward へ接続する
        void BindLight(D3D12_GPU_VIRTUAL_ADDRESS address);
        /// @brief ビュー専用の SRV 枠に Shadow Map を設定する。UINT32_MAX で影無効
        void BindShadowMap(ID3D12Device* device, const DX12Descriptors& descriptors, std::size_t viewIndex, UINT srvIndex);

        /// @brief フレーム内で共有する System Texture テーブルを一度だけバインドする
        /// @return 成功: true / System Texture の Descriptor を取得できない場合: false
        bool BindSystemTexture(ID3D12Device* device, const DX12Resources& resources,
            const DX12Descriptors& descriptors, AssetHandle<Texture> handle);
        bool EndDraw(DX12Device& device, DX12Presentation& presentation, const DX12Descriptors& descriptors,
            bool presentMain, DXRenderTarget* presentTarget,
            std::span<DXRenderTarget* const> drawnTargets = {},
            std::span<IOverlayHook* const> overlayHooks = {},
            std::size_t slotIndex = 0, RenderTimings* timings = nullptr);
        D3D12_GPU_VIRTUAL_ADDRESS UploadDrawData(ID3D12Device* device, std::span<const std::byte> bytes);
        void Finalize();

        /// @brief フレーム内で共有するMaterial定数とTextureテーブルをバインドする
        /// @pre MaterialにはShaderが設定され、記録中は定数とTextureが変わらない
        /// @return 成功: true / 初回のUploadまたはDescriptor確保に失敗: false
        bool BindMaterial(ID3D12Device* device, const DX12Resources& resources,
            const DX12Descriptors& descriptors, const Material& material);

        /// @brief UI Draw 用の MainImage を space3 へバインドする
        /// @return descriptor を取得できた: true / UI descriptor 容量超過: false
        bool BindMainImage(ID3D12Device* device, const DX12Resources& resources, const DX12Descriptors& descriptors,
            AssetHandle<Texture> handle);

        /// @brief Shader の要求 Stream を接続して解決済み SubMesh を描画する
        void DrawMesh(const DX12Resources& resources, const DXMesh& mesh, const SubMesh& range,
            PrimitiveTopologyType topology, std::span<const VertexStream> streams, UINT instanceCount);

        ID3D12GraphicsCommandList* GetCommandList() { return Current().commandList.Get(); }

    private:
        struct MaterialBinding
        {
            D3D12_GPU_VIRTUAL_ADDRESS m_constants;
            D3D12_GPU_DESCRIPTOR_HANDLE m_textures;
        };

        struct FrameContext
        {
            struct DrawDataPage
            {
                ComPtr<ID3D12Resource> resource;
                std::byte* mappedData = nullptr;
            };

            ComPtr<ID3D12CommandAllocator> commandAllocator;
            ComPtr<ID3D12GraphicsCommandList> commandList;
            ComPtr<ID3D12Resource> perFrameCB;
            ComPtr<ID3D12DescriptorHeap> srvVisibleHeap; // フレームごとのSRVヒープ

            // Material Texture のテーブル数。各テーブルは MAX_MATERIAL_TEXTURE 枠を占める。
            int visibleSRVCount = 0;
            std::unordered_map<const Material*, MaterialBinding> m_materialBindings;
            std::unordered_map<uint32_t, D3D12_GPU_DESCRIPTOR_HANDLE> m_uiTextureBindings;
            std::vector<DrawDataPage> drawDataPages;
            std::size_t drawDataOffset = 0;

            // この番号が完了するまで Allocator、定数、Descriptor を上書きしない。
            UINT64 fenceValue = 0;
        };

        D3D12_GPU_DESCRIPTOR_HANDLE CopyMaterialTextures(ID3D12Device* device, const DX12Descriptors& descriptors,
            const std::array<int, MAX_MATERIAL_TEXTURE>& slots);

        FrameContext& Current() { return m_FrameContexts[m_frameIndex]; }
        FrameContext m_FrameContexts[DX12_FRAME_COUNT];
        int m_frameIndex = 0;
    };
}

#endif // _DX12_FRAMES_H_
