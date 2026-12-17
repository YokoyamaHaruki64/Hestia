/*=============================================================================

 File   : ProfilerModules.h
 Desc   : Main・Render・Rendering・CullingをProfilerウィンドウへ公開する

------------------------------------------------------------------------------

 Date   : 2026/12/17
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _PROFILER_MODULES_H_
#define _PROFILER_MODULES_H_

#include "Editor/Profiler/IProfilerModule.h"

namespace Hestia
{
    class ProfilerDetailsBuilder;

    /// @brief 全CPUスレッドのHierarchyとTimelineを描画する
    class ProfilerCpuDetails
    {
    public:
        /// @brief 選択フレームのHierarchyを両スレッド共通の表に描画する
        void DrawHierarchy(ProfilerDetailsBuilder& details);

        /// @brief 履歴上を移動できるTimelineに両スレッドを描画する
        void DrawTimeline(const FrameRecord& frame, ProfilerDetailsBuilder& details, const Profiler::ReadHistory& history);

    private:
        std::uint64_t m_sortedRevision = 0;
        std::uint64_t m_timelineFrameId = 0;
        double m_timelineStartMs = 0.0;
        double m_timelineSpanMs = 0.0;
    };

    class MainThreadModule final : public IProfilerModule
    {
    public:
        MainThreadModule();
    };

    class RenderThreadModule final : public IProfilerModule
    {
    public:
        RenderThreadModule();
    };

    class RenderingModule final : public IProfilerModule
    {
    public:
        RenderingModule();
        /// @brief 選択フレームの統計を全ビューとパス単位で描画する
        void DrawDetails(const FrameRecord& frame) const;
    };

    class CullingModule final : public IProfilerModule
    {
    public:
        CullingModule();
        /// @brief 選択フレームの統計を全ビューとパス単位で描画する
        void DrawDetails(const FrameRecord& frame) const;
    };
}

#endif // _PROFILER_MODULES_H_
