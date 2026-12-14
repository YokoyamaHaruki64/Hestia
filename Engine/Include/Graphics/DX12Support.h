/*=============================================================================

 File   : DX12Support.h
 Desc   : DX12 内部の共通容量と診断。

------------------------------------------------------------------------------

 Date   : 2026/11/07
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _DX12_SUPPORT_H_
#define _DX12_SUPPORT_H_

#include "Graphics/DX12Object.h"

namespace Hestia
{
    inline constexpr int DX12_FRAME_COUNT = 2;
    inline constexpr int DX12_MAX_MATERIAL_COUNT = 1 << 15;
    inline constexpr UINT DX12_SYSTEM_TEXTURE_COUNT = 16;
    inline constexpr UINT DX12_MAX_UI_TEXTURE_COUNT = 2048;
    inline constexpr UINT DX12_MAX_VIEW_SHADOW_SRV_COUNT = 8;
    inline constexpr UINT DX12_SHADOW_MAP_SIZE = 2048;
    inline constexpr DXGI_FORMAT DX12_SHADOW_DEPTH_FORMAT = DXGI_FORMAT_D32_FLOAT;
    inline constexpr DXGI_FORMAT DX12_SHADOW_SRV_FORMAT = DXGI_FORMAT_R32_FLOAT;

    // 共通 Root Signature で使用する CBV と Descriptor Table の位置。
    enum class DX12RootParameterIndex
    {
        PerFrameCBV, PerObjectCBV, PerMaterialCBV, CameraCBV, PerSystemSRV, PerMaterialSRV,
        InstancesSRV, UITextureSRV, LightCBV, ShadowMapSRV, Count
    };

    inline bool CheckDX12Result(HRESULT hr, const wchar_t* message)
    {
        if (FAILED(hr))
        {
            MessageBox(nullptr, message, L"Error", MB_OK);
            return false;
        }
        return true;
    }
}

#endif // _DX12_SUPPORT_H_
