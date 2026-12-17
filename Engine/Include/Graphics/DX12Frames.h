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
#include "Profiler/ProfilerConfig.h"
#include "Profiler/ProfilerTypes.h"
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
    class IOverlayHook;
    enum class PrimitiveTopologyType;

    /// @brief フレームのフェンスと同じ寿命を持つコマンド記録・定数 を保持する。
    class DX12Frames
    {
    public:
        static constexpr std::size_t DRAW_DATA_PAGE_SIZE = 1u << 20;

        bool CreateCommandLists(ID3D12Device* device, UINT64 timestampFrequency = 0);
        bool CreateConstants(ID3D12Device* device);
        /// @brief 描画を開始し、ビューがあれば共通ヒープとフレーム定数をバインドする
        bool BeginDraw(DX12Device& device, const DX12Pipelines& pipelines, const DX12Descriptors& descriptors,
            bool hasViews, const PerFrameConstants& constants, std::uint64_t profileFrameId = 0,
            ProfileRecordMode profileMode = ProfileRecordMode::Off);
        /// @brief 指定ビューの記録前に、そのフレームへ書き込んだカメラ定数をバインドする
        void BindCamera(D3D12_GPU_VIRTUAL_ADDRESS address);
        /// @brief 現在のビューの LightConstants を ShadowCaster と Forward へ接続する
        void BindLight(D3D12_GPU_VIRTUAL_ADDRESS address);
        bool EndDraw(DX12Device& device, DX12Presentation& presentation, const DX12Descriptors& descriptors,
            bool presentMain, DXRenderTarget* presentTarget,
            std::span<DXRenderTarget* const> drawnTargets = {},
            std::span<IOverlayHook* const> overlayHooks = {},
            std::size_t slotIndex = 0);
        D3D12_GPU_VIRTUAL_ADDRESS UploadDrawData(ID3D12Device* device, std::span<const std::byte> bytes);
        void Finalize();

#if HESTIA_PROFILER_ENABLED
        /// @brief 各FrameContextが確保しているDraw Data用Uploadページの合計バイト数を返す
        std::uint64_t GetDrawDataUploadBytes() const;
#endif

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

#if HESTIA_PROFILE_GPU || HESTIA_TEST
        /// @brief 現在のDirect CommandListに入れ子のTimestamp区間を記録する
        class GpuScope
        {
        public:
            GpuScope(DX12Frames& frames, const char* name, GpuBreakdownCategory category);
            ~GpuScope();
            GpuScope(const GpuScope&) = delete;
            GpuScope& operator=(const GpuScope&) = delete;

        private:
            DX12Frames& m_frames;
            std::uint16_t m_index = NO_PARENT_SCOPE;
        };
#endif

    private:
#if HESTIA_PROFILE_GPU || HESTIA_TEST
        static constexpr UINT TIMESTAMP_QUERY_COUNT = 128;
#endif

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

#if HESTIA_PROFILE_GPU || HESTIA_TEST
            ComPtr<ID3D12QueryHeap> m_timestampHeap;
            ComPtr<ID3D12Resource> m_timestampReadback;
            std::array<GpuScopeEvent, TIMESTAMP_QUERY_COUNT / 2 - 1> m_gpuScopes{};
            std::uint64_t m_gpuFrameId = 0;
            ProfileRecordMode m_gpuMode = ProfileRecordMode::Off;
            UINT m_gpuScopeCount = 0;
            std::uint16_t m_gpuParent = NO_PARENT_SCOPE;
            bool m_gpuPending = false;
#endif
        };

        struct DrawDataAllocation
        {
            std::byte* m_mapped = nullptr;
            D3D12_GPU_VIRTUAL_ADDRESS m_gpuAddress = 0;
        };

        DrawDataAllocation AllocateDrawData(ID3D12Device* device, std::size_t byteSize);

#if HESTIA_PROFILE_GPU || HESTIA_TEST
        void CollectGpuTimestamps(FrameContext& frame);
        UINT64 m_timestampFrequency = 0;
#endif

        FrameContext& Current() { return m_FrameContexts[m_frameIndex]; }
        FrameContext m_FrameContexts[DX12_FRAME_COUNT];
        int m_frameIndex = 0;
    };
}

#endif // _DX12_FRAMES_H_
