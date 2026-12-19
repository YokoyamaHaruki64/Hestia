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
#include "Editor/Profiler/ProfilerDetailsBuilder.h"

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

    class GpuModule final : public IProfilerModule
    {
    public:
        GpuModule();

        /// @brief 選択フレームのPass HierarchyまたはGPU Timelineを描画する
        void DrawDetails(const FrameRecord& frame);

    private:
        void DrawTimeline();

        ProfilerCpuDetails m_hierarchy;
        ProfilerDetailsBuilder m_details;
        std::uint64_t m_frameId = 0;
        int m_detailMode = 0;
        double m_startMs = 0.0;
        double m_spanMs = 0.0;
    };

    class MemoryModule final : public IProfilerModule
    {
    public:
        MemoryModule();

        /// @brief 選択フレームのRAM・VRAMとGPU管理資源を表示する
        void DrawDetails(const FrameRecord& frame) const;
    };

    class EcsModule final : public IProfilerModule
    {
    public:
        EcsModule();

        /// @brief 選択フレームの構造統計とArchetypeを表示する
        void DrawDetails(const FrameRecord& frame);

    private:
        std::vector<std::size_t> m_sortedArchetypes;
        std::uint64_t m_frameId = 0;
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
