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
#include <atomic>
#include <mutex>
#include <span>
#include <unordered_map>
#include <vector>

namespace Hestia
{
    class DX12Device;
    class DX12Frames;
    class DX12Presentation;
    class DX12Descriptors;
    class DX12Pipelines;
    class DX12Resources;
    struct DrawCommand;
    struct InstanceLayout;
    class ViewTextures;
    class IOverlayHook;
    enum class PrimitiveTopologyType;

    /// @brief 記録範囲 1 つ分の記録先。プールから借りた CommandList と、Upload 領域の切り出し元を持つ
    /// @note 1 つの記録器は 1 つのスレッドだけが使う。DX12Frames::BeginRecord で作り、同じフレームの中で Close する
    class DX12CommandRecorder
    {
    public:
        ID3D12GraphicsCommandList* GetCommandList() const { return m_commandList; }
        DX12Frames& GetFrames() const { return *m_frames; }

        /// @brief 今フレームの Upload 領域へ書き込み、256 バイト境界の GPU アドレスを返す
        /// @return 転送先のアドレス。1 ページに収まらない大きさは 0
        D3D12_GPU_VIRTUAL_ADDRESS Upload(std::span<const std::byte> bytes);

        /// @brief Frame Setup で書き込んだカメラ定数を接続する
        void BindCamera(D3D12_GPU_VIRTUAL_ADDRESS address);
        /// @brief ShadowCaster と Forward が読む LightConstants を接続する
        void BindLight(D3D12_GPU_VIRTUAL_ADDRESS address);
        /// @brief シェーダーが名前の番号で引く、テクスチャの番号の表を接続する
        void BindTextures(D3D12_GPU_VIRTUAL_ADDRESS address);
        /// @brief CS が読むカメラ定数、ライト定数、テクスチャの番号の表を接続する
        void BindComputeView(D3D12_GPU_VIRTUAL_ADDRESS camera, D3D12_GPU_VIRTUAL_ADDRESS light,
            D3D12_GPU_VIRTUAL_ADDRESS textures);

        /// @brief Frame Setup で転送済みの Material 定数を Root CBV に接続する
        /// @return 成功: true / 未転送または転送に失敗: false
        bool BindMaterial(const DXMaterial& material);

        /// @brief バッチのインスタンスを Shader のストライドで連続転送する
        bool BindInstances(const InstanceLayout& layout, std::span<const DrawCommand> commands,
            std::span<const RenderItem> items);

        /// @brief 同じ並びで前フレームの World 行列を転送する。GBuffer の Pass だけが使う
        /// @pre BindInstances が同じ commands で成功している
        void BindPreviousWorlds(std::span<const DrawCommand> commands, std::span<const RenderItem> items);

        /// @brief Shader の要求 Stream を接続して解決済み SubMesh を描画する
        void DrawMesh(const DX12Resources& resources, const DXMesh& mesh, const SubMesh& range,
            PrimitiveTopologyType topology, std::span<const VertexStream> streams, UINT instanceCount);

        /// @brief 記録を閉じ、提出順に並べる CommandList を返す。D3D12 の失敗は Fatal
        ID3D12CommandList* Close();

    private:
        friend class DX12Frames;

        DX12CommandRecorder(DX12Frames& frames, ID3D12GraphicsCommandList* commandList)
            : m_frames(&frames), m_commandList(commandList) {}

        // 予約済みのブロックから 256 バイト境界の領域を切り出す。足りなければブロックを予約し直す
        std::byte* Allocate(std::size_t byteSize, D3D12_GPU_VIRTUAL_ADDRESS& address);

        DX12Frames* m_frames;
        ID3D12GraphicsCommandList* m_commandList;       // 非所有。DX12Frames のプールが所有する
        std::byte* m_block = nullptr;                   // 予約済みブロックの未使用部分の先頭
        D3D12_GPU_VIRTUAL_ADDRESS m_blockAddress = 0;
        std::size_t m_blockRemaining = 0;
    };

    /// @brief フレームのフェンスと同じ寿命を持つ CommandList のプールと定数領域を保持する
    /// @note BeginRecord・AllocateGpuScope・FindMaterial はパスのジョブから同時に呼べる。他はレンダースレッドだけが呼ぶ
    class DX12Frames
    {
    public:
        static constexpr std::size_t DRAW_DATA_PAGE_SIZE = 1u << 20;
        static constexpr std::size_t DRAW_DATA_BLOCK_SIZE = 64u << 10;    // 記録器が一度に予約する大きさ
        static constexpr std::size_t INITIAL_COMMAND_LIST_COUNT = 64;     // フレームごとに初期化で作る CommandList の数

        void CreateCommandLists(ID3D12Device* device, UINT64 timestampFrequency);

        /// @brief 前回の利用の完了を待ってプールと定数領域を再利用し、フレーム定数を転送する。D3D12 の失敗は Fatal
        void BeginDraw(DX12Device& device, const DX12Pipelines& pipelines, const DX12Descriptors& descriptors,
            bool hasViews, const PerFrameConstants& constants, std::uint64_t profileFrameId,
            ProfileRecordMode profileMode);

        /// @brief プールから CommandList を借りて記録を始める。ビューがあれば共通ヒープとフレーム定数を設定する
        /// @note スレッドセーフ。プールが足りなければその場で足し、最初の 1 回だけ Warning を出す
        DX12CommandRecorder BeginRecord();

        /// @brief 渡された順にリストを並べ、オーバーレイを記録して送信し、Present とフレーム完了の Signal を積む
        /// @param commandLists パスとパス間のリスト。提出順に並べ、Close 済み
        /// @note D3D12／DXGI の失敗は Fatal
        void EndDraw(DX12Device& device, DX12Presentation& presentation, const DX12Descriptors& descriptors,
            bool presentMain, ViewTextures* presentTarget,
            std::span<ViewTextures* const> drawnTargets,
            std::span<const std::unique_ptr<IOverlayHook>> overlayHooks,
            std::size_t slotIndex, std::span<ID3D12CommandList* const> commandLists);

        /// @brief Frame Setup で、今フレームの Upload 領域へ書き込む
        /// @return 転送先のアドレス。1 ページに収まらない大きさは 0
        D3D12_GPU_VIRTUAL_ADDRESS UploadDrawData(std::span<const std::byte> bytes);
        void Finalize();

#if HESTIA_PROFILER_ENABLED
        /// @brief 各FrameContextが確保しているDraw Data用Uploadページの合計バイト数を返す
        std::uint64_t GetDrawDataUploadBytes() const;
#endif

        /// @brief Material 定数を今フレームの Upload 領域へ転送する。転送済みなら何もしない
        /// @note Frame Setup でだけ呼ぶ。記録中は FindMaterial で読むだけにする
        void PrepareMaterial(const DXMaterial& material);

        /// @brief Frame Setup で転送した Material 定数のアドレスを返す
        /// @return 未転送または転送に失敗: 0
        D3D12_GPU_VIRTUAL_ADDRESS FindMaterial(const DXMaterial& material) const;

        /// @brief Shader Pass のトポロジ種別を IA に設定するリスト形式へ変換する
        static D3D_PRIMITIVE_TOPOLOGY ToPrimitiveTopology(PrimitiveTopologyType topology);

#if HESTIA_PROFILE_GPU
        /// @brief GPU 区間の添字を予約する。開始と終了は WriteGpuTimestamp で記録する
        /// @param parent 親の区間。親は子より先に予約する
        /// @return 区間の添字。計測しないフレームと上限超過は NO_PARENT_SCOPE
        /// @note スレッドセーフ。予約した区間は、送信までに開始と終了の両方を記録する
        std::uint16_t AllocateGpuScope(const char* name, GpuBreakdownCategory category, std::uint16_t parent);

        /// @brief 予約した区間の開始または終了の Timestamp を記録する。NO_PARENT_SCOPE は何もしない
        void WriteGpuTimestamp(ID3D12GraphicsCommandList* commandList, std::uint16_t scope, bool end);

        /// @brief 記録器の CommandList の中で閉じる GPU 区間を記録する
        class GpuScope
        {
        public:
            GpuScope(DX12CommandRecorder& recorder, const char* name, GpuBreakdownCategory category,
                std::uint16_t parent = NO_PARENT_SCOPE);
            ~GpuScope();
            GpuScope(const GpuScope&) = delete;
            GpuScope& operator=(const GpuScope&) = delete;

        private:
            DX12Frames& m_frames;
            ID3D12GraphicsCommandList* m_commandList;
            std::uint16_t m_index = NO_PARENT_SCOPE;    // 区間の添字。NO_PARENT_SCOPE は計測なしまたは上限超過
        };
#endif

    private:
        friend class DX12CommandRecorder;

#if HESTIA_PROFILE_GPU
        // パス×ビューと分割記録の区間を収めるため、区間511個分を確保する
        static constexpr UINT TIMESTAMP_QUERY_COUNT = 1024;
#endif

        // プールの 1 組。Allocator に記録中のリストは 1 本だけにする
        struct CommandListEntry
        {
            ComPtr<ID3D12CommandAllocator> allocator;
            ComPtr<ID3D12GraphicsCommandList> commandList;
        };

        // 同じ Fence 値で保護される 1 フレーム分の記録資源
        struct FrameContext
        {
            // Draw ごとの定数とインスタンスデータを書き込む、常時 Map 済みの Upload ページ
            struct DrawDataPage
            {
                ComPtr<ID3D12Resource> resource;
                std::byte* mappedData = nullptr;        // Finalize まで Map を維持した書き込み先
            };

            std::vector<CommandListEntry> commandLists; // 不足時だけ追加し、フレームをまたいで再利用する
            std::size_t usedCommandLists = 0;           // 今フレームで貸した本数。m_mutex の下で読み書きする
            std::unordered_map<const DXMaterial*, D3D12_GPU_VIRTUAL_ADDRESS> materialBindings; // 今フレームで転送済みの Material 定数
            std::vector<DrawDataPage> drawDataPages;    // 不足時だけ追加し、フレームをまたいで再利用する
            std::size_t drawDataOffset = 0;             // 全ページを通した次の書き込み位置（バイト）。m_mutex の下で読み書きする

            // この番号が完了するまで Allocator と定数を上書きしない。
            UINT64 fenceValue = 0;

#if HESTIA_PROFILE_GPU
            ComPtr<ID3D12QueryHeap> timestampHeap;      // 0・1 はフレーム全体、2 以降は区間ごとの開始・終了
            ComPtr<ID3D12Resource> timestampReadback;
            std::array<GpuScopeEvent, TIMESTAMP_QUERY_COUNT / 2 - 1> gpuScopes{};
            std::uint64_t gpuFrameId = 0;               // 0 はこのフレームを計測しない
            ProfileRecordMode gpuMode = ProfileRecordMode::Off;
            std::atomic<std::uint32_t> gpuScopeCount{ 0 };  // 予約した区間の数。上限を超えた分も数える
            bool gpuPending = false;                    // 送信済みで、Fence 完了後に回収する計測がある
#endif
        };

        struct DrawDataAllocation
        {
            std::byte* mapped = nullptr;
            D3D12_GPU_VIRTUAL_ADDRESS gpuAddress = 0;
        };

        // 現在フレームの Upload ページから、256 バイトの倍数の領域を予約する。スレッドセーフ
        DrawDataAllocation ReserveDrawData(std::size_t alignedSize);
        // Allocator と CommandList の組を 1 つ作り、閉じた状態でプールへ足す
        void AddCommandList(FrameContext& frame);

#if HESTIA_PROFILE_GPU
        // Fence 完了済みのフレームから Timestamp を読み出して Profiler へ提出する
        void CollectGpuTimestamps(FrameContext& frame);
        UINT64 m_timestampFrequency = 0;                // Timestamp の Tick 毎秒。0 は計測なし
        ID3D12CommandList* m_beginList = nullptr;       // フレーム全体の開始 Timestamp だけを記録したリスト。計測しないフレームは null
#endif

        // 記録中のフレームの FrameContext を返す
        FrameContext& Current() { return m_frameContexts[m_frameIndex]; }
        const FrameContext& Current() const { return m_frameContexts[m_frameIndex]; }

        FrameContext m_frameContexts[DX12_FRAME_COUNT];
        int m_frameIndex = 0;                           // BeginDraw で進める記録中のフレーム
        ID3D12Device* m_device = nullptr;               // 非所有。DX12Device が所有する
        ID3D12DescriptorHeap* m_shaderVisibleHeap = nullptr;  // ビューがあるフレームで各リストに設定する
        ID3D12RootSignature* m_rootSignature = nullptr;
        D3D12_GPU_VIRTUAL_ADDRESS m_frameConstants = 0; // 0 はビューがなく、描画の状態を設定しないフレーム
        std::mutex m_mutex;                             // 記録中に複数スレッドが使うプールと Upload ページの確保を守る
        bool m_warnedCommandListGrowth = false;         // プールの不足を Warning にしたか
    };
}

#endif // _DX12_FRAMES_H_
