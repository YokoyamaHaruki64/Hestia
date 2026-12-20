/*=============================================================================

 File   : RenderTarget.h
 Desc   : メインスレッド側が所有する論理的な描画先設定を定義する。

------------------------------------------------------------------------------

 Date   : 2026/12/14
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _RENDER_TARGET_H_
#define _RENDER_TARGET_H_


#include "Utility/Include/Math/Vector2.h"

namespace Hestia
{
    /// @brief 描画先の論理寸法を保持するメインスレッド側クラス。形式は PSO と同じ既定の形式に固定する
    class RenderTarget
    {
    public:
        RenderTarget(int width = 0, int height = 0)
            : m_width(width)
            , m_height(height)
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
        /// @return 寸法を受け付けた・変更なし: true / 無効な寸法: false
        /// @note GPU 資源の再作成は次のフレーム先頭で行い、その成否は待たない
        bool Resize(int width, int height);

        int GetWidth() const { return m_width; }
        int GetHeight() const { return m_height; }
        Vector2 GetSize() const { return { static_cast<float>(m_width), static_cast<float>(m_height) }; }


    private:
        int m_width = 0;
        int m_height = 0;

    };
}

#endif // _RENDER_TARGET_H_
