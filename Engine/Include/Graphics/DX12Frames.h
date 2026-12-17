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
    struct DrawCommand;
    struct InstanceLayout;
    struct DXRenderTarget;
    struct RenderTimings;
    class IOverlayHook;
    enum class PrimitiveTopologyType;

    /// @brief フレームのフェンスと同じ寿命を持つコマンド記録・定数 を保持する。
    class DX12Frames
    {
    public:
        static constexpr std::size_t DRAW_DATA_PAGE_SIZE = 1u << 20;

        bool CreateCommandLists(ID3D12Device* device);
        bool CreateConstants(ID3D12Device* device);
        /// @brief 描画を開始し、ビューがあれば共通ヒープとフレーム定数をバインドする
        bool BeginDraw(DX12Device& device, const DX12Pipelines& pipelines, const DX12Descriptors& descriptors,
            bool hasViews, const PerFrameConstants& constants, RenderTimings* timings = nullptr);
        /// @brief 指定ビューの記録前に、そのフレームへ書き込んだカメラ定数をバインドする
        void BindCamera(D3D12_GPU_VIRTUAL_ADDRESS address);
        /// @brief 現在のビューの LightConstants を ShadowCaster と Forward へ接続する
        void BindLight(D3D12_GPU_VIRTUAL_ADDRESS address);
        bool EndDraw(DX12Device& device, DX12Presentation& presentation, const DX12Descriptors& descriptors,
            bool presentMain, DXRenderTarget* presentTarget,
            std::span<DXRenderTarget* const> drawnTargets = {},
            std::span<IOverlayHook* const> overlayHooks = {},
            std::size_t slotIndex = 0, RenderTimings* timings = nullptr);
        D3D12_GPU_VIRTUAL_ADDRESS UploadDrawData(ID3D12Device* device, std::span<const std::byte> bytes);
        void Finalize();

        /// @brief フレーム内で共有する Material の Root CBV をバインドする
        /// @return 成功: true / 初回の Upload に失敗: false
        bool BindMaterial(ID3D12Device* device, const DXMaterial& material);

        /// @brief バッチのインスタンスを Shader のストライドで連続転送する
        bool BindInstances(ID3D12Device* device, const InstanceLayout& layout, std::span<const DrawCommand> commands,
            std::span<const RenderItem> items, std::span<const Matrix4x4_SIMD> worldMatrices);

        /// @brief Shader の要求 Stream を接続して解決済み SubMesh を描画する
        void DrawMesh(const DX12Resources& resources, const DXMesh& mesh, const SubMesh& range,
            PrimitiveTopologyType topology, std::span<const VertexStream> streams, UINT instanceCount);

        ID3D12GraphicsCommandList* GetCommandList() { return Current().commandList.Get(); }

    private:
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
            std::unordered_map<const DXMaterial*, D3D12_GPU_VIRTUAL_ADDRESS> m_materialBindings;
            std::vector<DrawDataPage> drawDataPages;
            std::size_t drawDataOffset = 0;

            // この番号が完了するまで Allocator と定数を上書きしない。
            UINT64 fenceValue = 0;
        };

        struct DrawDataAllocation
        {
            std::byte* m_mapped = nullptr;
            D3D12_GPU_VIRTUAL_ADDRESS m_gpuAddress = 0;
        };

        DrawDataAllocation AllocateDrawData(ID3D12Device* device, std::size_t byteSize);

        FrameContext& Current() { return m_FrameContexts[m_frameIndex]; }
        FrameContext m_FrameContexts[DX12_FRAME_COUNT];
        int m_frameIndex = 0;
    };
}

#endif // _DX12_FRAMES_H_
