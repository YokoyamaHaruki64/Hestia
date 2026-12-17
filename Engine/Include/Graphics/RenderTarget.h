/*=============================================================================

 File   : RenderTarget.h
 Desc   : メインスレッド側が所有する論理的な描画先設定を定義する。

------------------------------------------------------------------------------

 Date   : 2026/12/14
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _RENDER_TARGET_H_
#define _RENDER_TARGET_H_

#include <dxgiformat.h>
#include <winnt.h>

#include "Utility/Include/Math/Vector2.h"

namespace Hestia
{
    /// @brief 描画先の論理寸法とフォーマットを保持するメインスレッド側クラス
    class RenderTarget
    {
    public:
        RenderTarget(
            int width = 0,
            int height = 0,
            DXGI_FORMAT colorFormat = DXGI_FORMAT_R8G8B8A8_UNORM,
            DXGI_FORMAT depthFormat = DXGI_FORMAT_D24_UNORM_S8_UINT,
            UINT arraySize = 1)
            : m_width(width)
            , m_height(height)
            , m_colorFormat(colorFormat)
            , m_depthFormat(depthFormat)
            , m_arraySize(arraySize)
        {
        }

        RenderTarget(const RenderTarget&) = delete;
        RenderTarget& operator=(const RenderTarget&) = delete;
        RenderTarget(RenderTarget&&) = delete;
        RenderTarget& operator=(RenderTarget&&) = delete;

        /// @brief 初期化時の論理寸法を通知なしで設定する
        void SetInitialSize(int width, int height)
        {
            m_width = width;
            m_height = height;
        }

        /// @brief 正の整数ピクセルで描画先サイズを変更し、変化時のみ Graphics へ通知する
        /// @return 成功または変更なし: true / 無効寸法または反映失敗: false
        bool Resize(int width, int height);

        int GetWidth() const { return m_width; }
        int GetHeight() const { return m_height; }
        Vector2 GetSize() const { return { static_cast<float>(m_width), static_cast<float>(m_height) }; }
        DXGI_FORMAT GetColorFormat() const { return m_colorFormat; }
        DXGI_FORMAT GetDepthFormat() const { return m_depthFormat; }
        UINT GetArraySize() const { return m_arraySize; }

    private:
        int m_width = 0;
        int m_height = 0;
        DXGI_FORMAT m_colorFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
        DXGI_FORMAT m_depthFormat = DXGI_FORMAT_D24_UNORM_S8_UINT;
        UINT m_arraySize = 1;
    };
}

#endif // _RENDER_TARGET_H_
