/*=============================================================================

 File   : ProfilerViewState.h
 Desc   : Profilerのグラフ間で表示範囲と選択を共有する

------------------------------------------------------------------------------

 Date   : 2026/12/17
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _PROFILER_VIEW_STATE_H_
#define _PROFILER_VIEW_STATE_H_

#include <algorithm>
#include <cstdint>

namespace Hestia
{
    struct ProfilerViewState
    {
        std::uint64_t m_viewStart = 0;
        std::uint64_t m_viewEnd = 0;
        std::uint64_t m_viewCount = 1;
        std::uint64_t m_selectedFrameId = 0;
        std::uint64_t m_hoveredFrameId = 0;
        std::uint64_t m_nextHoveredFrameId = 0;
        bool m_followLive = true;

        /// @brief 指定した表示幅を保ち、収まる履歴の範囲を確定する
        void SetRange(std::int64_t start, std::uint64_t count, std::uint64_t oldest, std::uint64_t newest)
        {
            // 履歴が表示幅に満たない間も、左に空白を残して最新フレームを右端へ置く
            m_viewCount = std::max<std::uint64_t>(count, 1);
            const auto historySpan = std::min(m_viewCount, newest - oldest + 1);
            m_viewStart = static_cast<std::uint64_t>(std::clamp(start,
                static_cast<std::int64_t>(oldest), static_cast<std::int64_t>(newest - historySpan + 1)));
            m_viewEnd = m_viewStart + historySpan - 1;
        }

        /// @brief 左側の空白を含む表示幅をフレーム数で返す
        std::uint64_t GetCount() const { return m_viewCount; }

        /// @brief 表示範囲に重なる履歴のID幅を返す
        std::uint64_t GetHistorySpan() const { return m_viewEnd - m_viewStart + 1; }
    };
}

#endif // _PROFILER_VIEW_STATE_H_
