/*=============================================================================

 File   : DX12Support.h
 Desc   : DX12 内部の共通容量と診断。

------------------------------------------------------------------------------

 Date   : 2026/11/07
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _DX12_SUPPORT_H_
#define _DX12_SUPPORT_H_

#include <cstdint>
#include <format>
#include <source_location>
#include <string_view>

#include "Graphics/DX12Object.h"
#include "Log/Logger.h"

namespace Hestia
{
    inline constexpr int DX12_FRAME_COUNT = 2;              // 同時に記録・実行するフレーム数。受け渡し枠の数も兼ねる
    inline constexpr UINT DX12_SHADOW_MAP_SIZE = 2048;      // 各カスケードの一辺（ピクセル）
    inline constexpr DXGI_FORMAT DX12_SHADOW_DEPTH_FORMAT = DXGI_FORMAT_D32_FLOAT;
    inline constexpr DXGI_FORMAT DX12_SHADOW_SRV_FORMAT = DXGI_FORMAT_R32_FLOAT;

    // 共通 Root Signature のパラメータ位置
    enum class DX12RootParameterIndex
    {
        PerFrameCBV, CameraCBV, LightCBV, PerMaterialCBV, DrawConstants, InstancesSRV, Count
    };

    /// @brief D3D12／DXGI の呼び出しの結果を確かめ、失敗なら HRESULT を付けて Fatal で終了する
    /// @param message 失敗した操作の説明
    /// @param source Fatal の記録に残す呼び出し位置
    /// @note デバイスを作り直す仕組みを持たないため、どのスレッドで失敗しても回復しない
    inline void CheckDX12Result(HRESULT hr, std::string_view message,
        const std::source_location& source = std::source_location::current())
    {
        if (FAILED(hr))
            Logger::Fatal(std::format("{} (HRESULT 0x{:08X})", message, static_cast<std::uint32_t>(hr)), source);
    }
}

#endif // _DX12_SUPPORT_H_
