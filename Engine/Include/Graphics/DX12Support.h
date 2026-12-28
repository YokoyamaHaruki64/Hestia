/*=============================================================================

 File   : DX12Support.h
 Desc   : DX12 内部の共通容量と診断。

------------------------------------------------------------------------------

 Date   : 2026/11/07
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _DX12_SUPPORT_H_
#define _DX12_SUPPORT_H_

#include <cstddef>
#include <cstdint>
#include <format>
#include <source_location>
#include <span>
#include <string_view>

#include "Graphics/DX12Types.h"
#include "Log/Logger.h"

namespace Hestia
{
    inline constexpr UINT DX12_SHADOW_MAP_SIZE = 2048;      // 各カスケードの一辺（ピクセル）

    /// @brief 共通 Root Signature のパラメータ位置
    namespace DX12RootParameterIndex
    {
        enum : UINT
        {
            PerFrameCBV, CameraCBV, LightCBV, PerMaterialCBV, DrawConstants, InstancesSRV,
            ShadingModelCBV, PreviousWorldsSRV, TexturesCBV, Count
        };
    }

    /// @brief 値を、そのまま GPU へ転送するバイト列として見る
    template<class T>
    std::span<const std::byte> AsBytes(const T& value)
    {
        return std::as_bytes(std::span(&value, 1));
    }

    /// @brief CBV と Root SRV の開始アドレスに必要な 256 バイト境界へ切り上げる
    constexpr std::size_t Align256(std::size_t size) { return (size + 255) & ~std::size_t{ 255 }; }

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
