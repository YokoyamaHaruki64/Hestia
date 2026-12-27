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
#include "Graphics/DX12CommandRecorder.h"
#include "Graphics/DX12GpuTimer.h"
#include "Graphics/DX12Support.h"
#include <mutex>
#include <span>
#include <unordered_map>
#include <vector>

namespace Hestia
{
    class DX12Device;

    /// @brief CommandList のプール、Upload 領域、GPU の計測を、フレームのフェンスと同じ寿命で使い回す
    /// @note BeginRecord・UploadDrawData・FindMaterial はパスのジョブから同時に呼べる。他はレンダースレッドだけが呼ぶ
    class DX12Frames
    {
    public:
        static constexpr std::size_t DRAW_DATA_PAGE_SIZE = 1u << 20;     // 1 回の転送で書ける大きさの上限
        static constexpr std::size_t INITIAL_COMMAND_LIST_COUNT = 64;    // フレームごとに初期化で作る CommandList の数

        /// @param shaderVisibleHeap 各リストに設定する Bindless の共通ヒープ
        /// @param rootSignature 各リストに設定する共通の Root Signature
        void Initialize(DX12Device& device, ID3D12DescriptorHeap* shaderVisibleHeap, ID3D12RootSignature* rootSignature);
        void Finalize();

        /// @brief 前回の利用の完了を待ってプールと定数領域を再利用し、フレーム定数を転送する。D3D12 の失敗は Fatal
        void BeginFrame(const PerFrameConstants& constants);

        /// @brief フレームの完了を示す Signal を積む。完了するまで、同じ枠の BeginFrame は待つ
        /// @pre このフレームの送信と Present を積み終えている
        void EndFrame();

        /// @brief プールから CommandList を借り、共通ヒープ・Root Signature・フレーム定数を設定して記録を始める
        /// @note プールが足りなければその場で足し、最初の 1 回だけ Warning を出す
        DX12CommandRecorder BeginRecord();

        /// @brief 今フレームの Upload 領域へ書き込み、256 バイト境界の GPU アドレスを返す
        /// @pre 大きさが DRAW_DATA_PAGE_SIZE 以下
        D3D12_GPU_VIRTUAL_ADDRESS UploadDrawData(std::span<const std::byte> bytes);

        /// @brief Material 定数を今フレームの Upload 領域へ転送する
        /// @note Frame Setup でだけ呼ぶ。記録中は FindMaterial で読むだけにする
        void PrepareMaterial(const DXMaterial& material);

        /// @brief Frame Setup で転送した Material 定数のアドレスを返す
        /// @return 未転送または転送に失敗: 0
        D3D12_GPU_VIRTUAL_ADDRESS FindMaterial(const DXMaterial& material) const;

        /// @brief 今フレームの GPU 計測
        DX12GpuTimer& GetGpuTimer() { return Current().gpuTimer; }

#if HESTIA_PROFILER_ENABLED
        /// @brief 各FrameContextが確保しているDraw Data用Uploadページの合計バイト数を返す
        std::uint64_t GetDrawDataUploadBytes() const;
#endif

    private:
        friend class DX12CommandRecorder;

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
            DX12GpuTimer gpuTimer;

            // この番号が完了するまで Allocator と定数を上書きしない。
            UINT64 fenceValue = 0;
        };

        // 現在フレームの Upload ページから、256 バイトの倍数の領域を予約する。スレッドセーフ
        UploadAllocation ReserveDrawData(std::size_t alignedSize);
        // Allocator と CommandList の組を 1 つ作り、閉じた状態でプールへ足す
        void AddCommandList(FrameContext& frame);

        // 記録中のフレームの FrameContext を返す
        FrameContext& Current() { return m_frameContexts[m_frameIndex]; }
        const FrameContext& Current() const { return m_frameContexts[m_frameIndex]; }

        FrameContext m_frameContexts[DX12_FRAME_COUNT];
        int m_frameIndex = 0;                           // BeginFrame で進める記録中のフレーム
        DX12Device* m_device = nullptr;                 // 非所有。次の 2 つも、DX12Backend の機能クラスから借用する
        ID3D12DescriptorHeap* m_shaderVisibleHeap = nullptr;
        ID3D12RootSignature* m_rootSignature = nullptr;
        D3D12_GPU_VIRTUAL_ADDRESS m_frameConstants = 0; // 今フレームの Upload 領域に書いたフレーム定数
        std::mutex m_mutex;                             // 記録中に複数スレッドが使うプールと Upload ページの確保を守る
        bool m_warnedCommandListGrowth = false;         // プールの不足を Warning にしたか
    };
}

#endif // _DX12_FRAMES_H_
