/*=============================================================================

 File   : DX12Device.h
 Desc   : デバイス、Direct Queue、共有フェンスを管理する。

------------------------------------------------------------------------------

 Date   : 2026/11/07
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _DX12_DEVICE_H_
#define _DX12_DEVICE_H_

#include "Graphics/DX12Types.h"
#include <dxgi1_6.h>
#include "Profiler/ProfilerConfig.h"

namespace Hestia
{
    /// @brief 描画と転送で共用するデバイス、キュー、フェンスを所有する。
    class DX12Device
    {
    public:
        /// @brief 最低要件を満たすアダプタで Device を作る。満たすものがなければ Fatal で終了する
        /// @param debugLayer Development 構成で Debug Layer を有効にするか。Shipping では無視する
        void CreateDevice(ComPtr<IDXGIFactory7>& dxgiFactory, bool forceWarp = false, bool debugLayer = true);
        void CreateQueue();
        void CreateFence();
        /// @brief Queue に積んだ作業の完了を待つ。未初期化なら何もしない。D3D12 の失敗は Fatal
        void WaitForGPU();
        /// @brief 指定した Fence 値の完了まで待つ。完了済みなら待たない
        void WaitForFenceValue(UINT64 fenceValue);
        void Finalize();

        ID3D12Device* GetDevice() const { return m_device.Get(); }
        /// @brief Direct QueueのTimestamp周波数を返す。取得不能時は0
        UINT64 GetTimestampFrequency() const { return m_timestampFrequency; }

#if HESTIA_PROFILER_ENABLED
        /// @brief 選定済みAdapterのローカルメモリ使用量と予算を取得する。取得不能時は両方0
        void QueryLocalVideoMemory(std::uint64_t& usageBytes, std::uint64_t& budgetBytes) const;
#endif

        ID3D12CommandQueue* GetQueue() const { return m_commandQueue.Get(); }
        ID3D12Fence* GetFence() const { return m_fence.Get(); }
        HANDLE GetFenceEvent() const { return m_fenceEvent; }

        // 転送とフレーム描画で共通のフェンス番号を発行する。
        UINT64 NextFenceValue() { return ++m_globalFenceValue; }
        UINT64 LastFenceValue() const { return m_globalFenceValue; }

    private:
        UINT64 m_timestampFrequency = 0;                // Direct Queue の Tick 毎秒。0 は計測不可
#if HESTIA_PROFILER_ENABLED
        ComPtr<IDXGIAdapter4> m_adapter;                // VRAM 使用量の問い合わせ先
#endif
        ComPtr<ID3D12Device> m_device;
        ComPtr<ID3D12CommandQueue> m_commandQueue;
        ComPtr<ID3D12Fence> m_fence;                    // 転送とフレーム描画で共用する単一の Fence
        HANDLE m_fenceEvent = nullptr;                  // Fence 待ちで共用する自動リセットイベント
        UINT64 m_globalFenceValue = 0;                  // 最後に発行した Fence 値。Signal 済みとは限らない
    };
}

#endif // _DX12_DEVICE_H_
