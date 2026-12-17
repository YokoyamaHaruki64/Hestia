/*=============================================================================

 File   : PerformanceWindow.h
 Desc   : 確定した Profiler の履歴と、系列ごとの表示状態を管理する。

------------------------------------------------------------------------------

 Date   : 2026/12/06
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _PERFORMANCE_WINDOW_H_
#define _PERFORMANCE_WINDOW_H_

#include "Editor/Panel/EditorWindow.h"
#include <array>
#include <vector>
#include "Editor/Profiler.h"

namespace Hestia
{
    /// @brief 確定した Profiler の履歴と、系列ごとの表示状態を管理する。
    class PerformanceWindow : public EditorWindow
    {
    public:
        PerformanceWindow() : EditorWindow(EditorWindowKind::Performance, "Performance") { m_visibleSeries.fill(true); }
        void Draw();

    private:
        std::array<bool, Profiler::SECTION_COUNT> m_visibleSeries{};
        bool m_paused = false;
        std::vector<Profiler::Frame> m_pausedFrames;
    };
}

#endif // _PERFORMANCE_WINDOW_H_
