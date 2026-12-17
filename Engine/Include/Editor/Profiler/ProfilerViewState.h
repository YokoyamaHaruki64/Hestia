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
        std::uint64_t m_selectedFrameId = 0;
        std::uint64_t m_hoveredFrameId = 0;
        std::uint64_t m_nextHoveredFrameId = 0;
        int m_selectedModuleIndex = 0;
        bool m_followLive = true;

        /// @brief 履歴の有効範囲へクランプし、指定したフレーム数を表示する
        void SetRange(std::int64_t start, std::uint64_t count, std::uint64_t oldest, std::uint64_t newest)
        {
            count = std::clamp<std::uint64_t>(count, 1, newest - oldest + 1);
            m_viewStart = static_cast<std::uint64_t>(std::clamp(start,
                static_cast<std::int64_t>(oldest), static_cast<std::int64_t>(newest - count + 1)));
            m_viewEnd = m_viewStart + count - 1;
        }

        std::uint64_t GetCount() const { return m_viewEnd - m_viewStart + 1; }
    };
}

#endif // _PROFILER_VIEW_STATE_H_
