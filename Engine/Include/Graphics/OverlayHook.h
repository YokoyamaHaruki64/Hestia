/*=============================================================================

 File   : OverlayHook.h
 Desc   : SwapChain 出力前のオーバーレイ記録フックと計測結果を定義する。

------------------------------------------------------------------------------

 Date   : 2026/12/14
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _OVERLAY_HOOK_H_
#define _OVERLAY_HOOK_H_

#include <cstddef>
#include <cstdint>
#include <d3d12.h>

namespace Hestia
{
    class DX12Presentation;
    class RenderTarget;

    /// @brief Overlay フックへ記録先と描画済みテクスチャ参照を一時貸与するコンテキスト
    class OverlayContext
    {
    public:
        ID3D12Device* device = nullptr;
        ID3D12GraphicsCommandList* commandList = nullptr;
        D3D12_CPU_DESCRIPTOR_HANDLE backBufferRtv{};
        std::size_t slotIndex = 0;                      // 描画中の GraphicsSystem の受け渡し枠の添字
        const DX12Presentation* presentation = nullptr; // GetColor の検索先。フックの呼び出し中だけ有効

        /// @brief 指定 RenderTarget に対応する描画済み Color リソースを取得する
        ID3D12Resource* GetColor(const RenderTarget* target) const;
    };

    /// @brief 描画末尾へ UI 等のオーバーレイ処理を差し込むフックインターフェース
    class IOverlayHook
    {
    public:
        virtual ~IOverlayHook() = default;

        /// @brief メイン CommandList 閉じ前に呼ばれる（最小化時は commandList == nullptr）
        virtual void RecordMain(const OverlayContext& context) = 0;

        /// @brief ExecuteCommandLists 直後、Fence Signal 前に呼ばれる
        virtual void PostExecute() = 0;
    };
}

#endif // _OVERLAY_HOOK_H_
