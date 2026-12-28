/*=============================================================================

 File   : DX12GpuTimer.h
 Desc   : GPU の区間を Timestamp で測り、Profiler へ提出する。

------------------------------------------------------------------------------

 Date   : 2026/12/28
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _DX12_GPU_TIMER_H_
#define _DX12_GPU_TIMER_H_

#include "Graphics/DX12Types.h"
#include <array>
#include <atomic>
#include <cstdint>

namespace Hestia
{
#if HESTIA_PROFILER_ENABLED && HESTIA_PROFILE_GPU
    class DX12CommandRecorder;

    /// @brief 1 フレーム分の GPU 区間を測り、GPU が終えてから Profiler へ提出する。DX12Frames の枠ごとに 1 つ持つ
    /// @note AllocateScope・WriteTimestamp はパスのジョブから同時に呼べる。他はレンダースレッドだけが呼ぶ
    class DX12GpuTimer
    {
    public:
        /// @brief Query と読み戻し先を作る。Timestamp を使えない環境では、計測だけを行わない
        /// @param frequency Timestamp の Tick 毎秒。0 は計測不可
        void Initialize(ID3D12Device* device, UINT64 frequency);
        void Finalize();

        /// @brief 前回この枠で測った結果を提出し、次のフレームの計測を始める
        /// @pre 前回この枠で送ったリストを GPU が終えている
        /// @return 計測するフレーム: true。最初に送るリストへ WriteFrameBegin を記録する
        bool BeginFrame(std::uint64_t frameId, ProfileRecordMode mode);

        /// @brief フレーム全体の開始を記録する
        void WriteFrameBegin(ID3D12GraphicsCommandList* commandList);

        /// @brief 最後に送るリストの末尾へ、フレーム全体の終了と結果の読み戻しを記録する。計測しないフレームは何もしない
        void WriteFrameEnd(ID3D12GraphicsCommandList* commandList);

        /// @brief 区間の添字を予約する。開始と終了は WriteTimestamp で記録する
        /// @param parent 親の区間。親は子より先に予約する
        /// @return 区間の添字。計測しないフレームと上限超過は NO_PARENT_SCOPE
        /// @note 予約した区間は、送信までに開始と終了の両方を記録する
        std::uint16_t AllocateScope(const char* name, GpuBreakdownCategory category,
            std::uint16_t parent = NO_PARENT_SCOPE);

        /// @brief 予約した区間の開始または終了を記録する。NO_PARENT_SCOPE は何もしない
        void WriteTimestamp(ID3D12GraphicsCommandList* commandList, std::uint16_t scope, bool end);

    private:
        // パス×ビューと分割記録の区間を収めるため、フレーム全体と区間 511 個分を確保する
        static constexpr UINT QUERY_COUNT = 1024;

        // 読み戻した Tick から区間の時間を求めて Profiler へ提出する
        void Submit();
        // 記録した区間の数を返す。上限を超えた予約は含めない
        UINT GetScopeCount() const;

        ComPtr<ID3D12QueryHeap> m_queries;              // 0・1 はフレーム全体、2 以降は区間ごとの開始・終了。null は計測不可
        ComPtr<ID3D12Resource> m_readback;
        double m_tickMs = 0.0;                          // 1 Tick の長さ
        std::array<GpuScopeEvent, QUERY_COUNT / 2 - 1> m_scopes{};
        std::atomic<std::uint32_t> m_scopeCount{ 0 };   // 予約した区間の数。上限を超えた分も数える
        std::uint64_t m_frameId = 0;                    // 測っているフレーム。0 は計測しない
        ProfileRecordMode m_mode = ProfileRecordMode::Off;
    };

    /// @brief 記録器の CommandList の中で閉じる GPU 区間。HE_PROFILE_GPU_SCOPE で使う
    class DX12GpuScope
    {
    public:
        DX12GpuScope(DX12CommandRecorder& recorder, const char* name, GpuBreakdownCategory category,
            std::uint16_t parent = NO_PARENT_SCOPE);
        ~DX12GpuScope() { m_timer.WriteTimestamp(m_commandList, m_scope, true); }
        DX12GpuScope(const DX12GpuScope&) = delete;
        DX12GpuScope& operator=(const DX12GpuScope&) = delete;

    private:
        DX12GpuTimer& m_timer;
        ID3D12GraphicsCommandList* m_commandList;
        std::uint16_t m_scope;                          // NO_PARENT_SCOPE は計測なしまたは上限超過
    };
#else
    // GPU を計測しない構成では、何もしない
    class DX12GpuTimer
    {
    public:
        void Initialize(ID3D12Device*, UINT64) {}
        void Finalize() {}
        bool BeginFrame(std::uint64_t, ProfileRecordMode) { return false; }
        void WriteFrameBegin(ID3D12GraphicsCommandList*) {}
        void WriteFrameEnd(ID3D12GraphicsCommandList*) {}
        std::uint16_t AllocateScope(const char*, GpuBreakdownCategory) { return NO_PARENT_SCOPE; }
        void WriteTimestamp(ID3D12GraphicsCommandList*, std::uint16_t, bool) {}
    };
#endif
}

#endif // _DX12_GPU_TIMER_H_
