/*=============================================================================

 File   : DX12Frames.h
 Desc   : フレームごとの記録資源と定数領域を管理する。

------------------------------------------------------------------------------

 Date   : 2026/11/07
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _DX12_FRAMES_H_
#define _DX12_FRAMES_H_

#include "Graphics/DX12Types.h"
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

        void CreateCommandLists(ID3D12Device* device, UINT64 timestampFrequency);
        /// @brief 描画を開始し、ビューがあれば共通ヒープとフレーム定数をバインドする。D3D12 の失敗は Fatal
        void BeginDraw(DX12Device& device, const DX12Pipelines& pipelines, const DX12Descriptors& descriptors,
            bool hasViews, const PerFrameConstants& constants, std::uint64_t profileFrameId,
            ProfileRecordMode profileMode);
        /// @brief 指定ビューの記録前に、そのフレームへ書き込んだカメラ定数をバインドする
        void BindCamera(D3D12_GPU_VIRTUAL_ADDRESS address);
        /// @brief 現在のビューの LightConstants を ShadowCaster と Forward へ接続する
        void BindLight(D3D12_GPU_VIRTUAL_ADDRESS address);
        /// @brief 記録を閉じて送信し、Present とフレーム完了の Signal を積む。D3D12／DXGI の失敗は Fatal
        void EndDraw(DX12Device& device, DX12Presentation& presentation, const DX12Descriptors& descriptors,
            bool presentMain, DXRenderTarget* presentTarget,
            std::span<DXRenderTarget* const> drawnTargets,
            std::span<const std::unique_ptr<IOverlayHook>> overlayHooks,
            std::size_t slotIndex);
        D3D12_GPU_VIRTUAL_ADDRESS UploadDrawData(ID3D12Device* device, std::span<const std::byte> bytes);
        void Finalize();

#if HESTIA_PROFILER_ENABLED
        /// @brief 各FrameContextが確保しているDraw Data用Uploadページの合計バイト数を返す
        std::uint64_t GetDrawDataUploadBytes() const;
#endif

        /// @brief Material 定数を今フレームの Upload 領域へ転送する。転送済みなら何もしない
        /// @note Frame Setup でだけ呼ぶ。記録中は BindMaterial で読むだけにする
        void PrepareMaterial(ID3D12Device* device, const DXMaterial& material);

        /// @brief Frame Setup で転送済みの Material 定数を Root CBV にバインドする
        /// @return 成功: true / 未転送または転送に失敗: false
        bool BindMaterial(const DXMaterial& material);

        /// @brief バッチのインスタンスを Shader のストライドで連続転送する
        bool BindInstances(ID3D12Device* device, const InstanceLayout& layout, std::span<const DrawCommand> commands,
            std::span<const RenderItem> items, std::span<const Matrix4x4_SIMD> worldMatrices);

        /// @brief Shader の要求 Stream を接続して解決済み SubMesh を描画する
        void DrawMesh(const DX12Resources& resources, const DXMesh& mesh, const SubMesh& range,
            PrimitiveTopologyType topology, std::span<const VertexStream> streams, UINT instanceCount);

        /// @brief Shader Pass のトポロジ種別を IA に設定するリスト形式へ変換する
        static D3D_PRIMITIVE_TOPOLOGY ToPrimitiveTopology(PrimitiveTopologyType topology);

        ID3D12GraphicsCommandList* GetCommandList() { return Current().commandList.Get(); }

#if HESTIA_PROFILE_GPU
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
            std::uint16_t m_index = NO_PARENT_SCOPE;    // 区間の添字。NO_PARENT_SCOPE は計測なしまたは上限超過
        };
#endif

    private:
#if HESTIA_PROFILE_GPU
        // パス×ビューと分割記録の区間を収めるため、区間511個分を確保する
        static constexpr UINT TIMESTAMP_QUERY_COUNT = 1024;
#endif

        // 同じ Fence 値で保護される 1 フレーム分の記録資源
        struct FrameContext
        {
            // Draw ごとの定数とインスタンスデータを書き込む、常時 Map 済みの Upload ページ
            struct DrawDataPage
            {
                ComPtr<ID3D12Resource> resource;
                std::byte* mappedData = nullptr;        // Finalize まで Map を維持した書き込み先
            };

            ComPtr<ID3D12CommandAllocator> commandAllocator;
            ComPtr<ID3D12GraphicsCommandList> commandList;
            std::unordered_map<const DXMaterial*, D3D12_GPU_VIRTUAL_ADDRESS> materialBindings; // 今フレームで転送済みの Material 定数
            std::vector<DrawDataPage> drawDataPages;    // 不足時だけ追加し、フレームをまたいで再利用する
            std::size_t drawDataOffset = 0;             // 全ページを通した次の書き込み位置（バイト）

            // この番号が完了するまで Allocator と定数を上書きしない。
            UINT64 fenceValue = 0;

#if HESTIA_PROFILE_GPU
            ComPtr<ID3D12QueryHeap> timestampHeap;      // 0・1 はフレーム全体、2 以降は区間ごとの開始・終了
            ComPtr<ID3D12Resource> timestampReadback;
            std::array<GpuScopeEvent, TIMESTAMP_QUERY_COUNT / 2 - 1> gpuScopes{};
            std::uint64_t gpuFrameId = 0;               // 0 はこのフレームを計測しない
            ProfileRecordMode gpuMode = ProfileRecordMode::Off;
            UINT gpuScopeCount = 0;
            std::uint16_t gpuParent = NO_PARENT_SCOPE;  // 現在開いている区間の添字
            bool gpuPending = false;                    // 送信済みで、Fence 完了後に回収する計測がある
#endif
        };

        struct DrawDataAllocation
        {
            std::byte* mapped = nullptr;
            D3D12_GPU_VIRTUAL_ADDRESS gpuAddress = 0;
        };

        // 現在フレームの Upload ページから 256 バイト境界の領域を確保する
        DrawDataAllocation AllocateDrawData(ID3D12Device* device, std::size_t byteSize);

#if HESTIA_PROFILE_GPU
        // Fence 完了済みのフレームから Timestamp を読み出して Profiler へ提出する
        void CollectGpuTimestamps(FrameContext& frame);
        UINT64 m_timestampFrequency = 0;                // Timestamp の Tick 毎秒。0 は計測なし
#endif

        // 記録中のフレームの FrameContext を返す
        FrameContext& Current() { return m_frameContexts[m_frameIndex]; }
        FrameContext m_frameContexts[DX12_FRAME_COUNT];
        int m_frameIndex = 0;                           // BeginDraw で進める記録中のフレーム
    };
}

#endif // _DX12_FRAMES_H_
