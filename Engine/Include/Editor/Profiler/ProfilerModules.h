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
    /// @brief MainとRenderのCPU区間に共通する階層・タイムライン表示
    class ThreadProfilerModule : public IProfilerModule
    {
    public:
        void DrawDetails(const FrameRecord& frame, ProfilerDetailsBuilder& details) override;

    protected:
        ThreadProfilerModule(const char* name, ProfileThreadKind thread, std::span<const ProfilerSeries> series);

    private:
        void DrawHierarchy(ProfilerDetailsBuilder& details);
        void DrawTimeline(std::uint64_t frameId, const ProfilerDetailsBuilder& details);

        ProfileThreadKind m_thread;
        std::uint64_t m_sortedRevision = 0;
        std::uint64_t m_timelineFrameId = 0;
        double m_timelineStartMs = 0.0;
        double m_timelineSpanMs = 0.0;
        bool m_showAllThreads = false;
    };

    class MainThreadModule final : public ThreadProfilerModule
    {
    public:
        MainThreadModule();
    };

    class RenderThreadModule final : public ThreadProfilerModule
    {
    public:
        RenderThreadModule();
    };

    class RenderingModule final : public IProfilerModule
    {
    public:
        RenderingModule();
        void DrawDetails(const FrameRecord& frame, ProfilerDetailsBuilder&) override;
    };

    class CullingModule final : public IProfilerModule
    {
    public:
        CullingModule();
        void DrawDetails(const FrameRecord& frame, ProfilerDetailsBuilder&) override;
    };
}

#endif // _PROFILER_MODULES_H_
