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
    inline constexpr UINT DX12_SHADOW_MAP_SIZE = 2048;
    inline constexpr DXGI_FORMAT DX12_SHADOW_DEPTH_FORMAT = DXGI_FORMAT_D32_FLOAT;
    inline constexpr DXGI_FORMAT DX12_SHADOW_SRV_FORMAT = DXGI_FORMAT_R32_FLOAT;

    // 共通 Root Signature のパラメータ位置
    enum class DX12RootParameterIndex
    {
        PerFrameCBV, CameraCBV, LightCBV, PerMaterialCBV, PerObjectCBV, DrawConstants, InstancesSRV, Count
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
