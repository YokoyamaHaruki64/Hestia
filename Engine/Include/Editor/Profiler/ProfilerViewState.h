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
        std::uint64_t viewStart = 0;
        std::uint64_t viewEnd = 0;
        std::uint64_t viewCount = 1;
        std::uint64_t selectedFrameId = 0;
        std::uint64_t hoveredFrameId = 0;
        std::uint64_t nextHoveredFrameId = 0;
        bool followLive = true;

        /// @brief 指定した表示幅を保ち、収まる履歴の範囲を確定する
        void SetRange(std::int64_t start, std::uint64_t count, std::uint64_t oldest, std::uint64_t newest)
        {
            // 履歴が表示幅に満たない間も、左に空白を残して最新フレームを右端へ置く
            viewCount = std::max<std::uint64_t>(count, 1);
            const auto historySpan = std::min(viewCount, newest - oldest + 1);
            viewStart = static_cast<std::uint64_t>(std::clamp(start,
                static_cast<std::int64_t>(oldest), static_cast<std::int64_t>(newest - historySpan + 1)));
            viewEnd = viewStart + historySpan - 1;
        }

        /// @brief 左側の空白を含む表示幅をフレーム数で返す
        std::uint64_t GetCount() const { return viewCount; }

        /// @brief 表示範囲に重なる履歴のID幅を返す
        std::uint64_t GetHistorySpan() const { return viewEnd - viewStart + 1; }
    };
}

#endif // _PROFILER_VIEW_STATE_H_
