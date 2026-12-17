/*=============================================================================

 File   : ViewStatsOverlay.h
 Desc   : SceneとGameで共有するStatsの表示を管理する

------------------------------------------------------------------------------

 Date   : 2026/12/18
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _VIEW_STATS_OVERLAY_H_
#define _VIEW_STATS_OVERLAY_H_

#include <string>

struct ImVec2;

namespace Hestia
{
    class RenderTarget;

    /// @brief 画像に重ねるStatsの表示状態と文字列キャッシュを保持する
    class ViewStatsOverlay
    {
    public:
        /// @brief 現在のウィンドウのMenuBarへStatsトグルを配置する
        void DrawToolbar();

        /// @brief 入力を消費せず、画像の実矩形にターゲットのStatsを重ねる
        void Draw(const RenderTarget* target, const ImVec2& imageMin, const ImVec2& imageMax);

        /// @brief Statsが表示設定で有効か返す
        bool IsEnabled() const { return m_enabled; }

    private:
        void RefreshText(const RenderTarget* target);

        std::string m_text;
        double m_nextRefresh = 0.0;
        bool m_enabled = false;
    };
}

#endif // _VIEW_STATS_OVERLAY_H_
