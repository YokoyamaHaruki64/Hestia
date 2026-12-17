/*=============================================================================

 File   : RenderTarget.cpp
 Desc   : RenderTarget の寸法検証とリサイズ通知を実装する。

------------------------------------------------------------------------------

 Date   : 2026/12/14
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Graphics/RenderTarget.h"

#include <d3d12.h>

#include "Graphics/GraphicsSystem.h"

namespace Hestia
{
    bool RenderTarget::Resize(int width, int height)
    {
        constexpr int maxDimension = static_cast<int>(D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION);
        if (width < 1 || width > maxDimension || height < 1 || height > maxDimension)
            return false;

        if (m_width == width && m_height == height)
            return true;

        // 反映に成功した寸法だけを論理状態として確定する
        if (!GraphicsSystem::NotifyRenderTargetResized(this, width, height))
            return false;

        m_width = width;
        m_height = height;
        return true;
    }
}
