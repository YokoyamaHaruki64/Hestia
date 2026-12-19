/*=============================================================================

 File   : ProfilerWindow.h
 Desc   : Overview、Breakdown、Detailsを統合するEditorパネル

------------------------------------------------------------------------------

 Date   : 2026/12/17
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _PROFILER_WINDOW_H_
#define _PROFILER_WINDOW_H_

#include "Editor/EditorState.h"
#include "Editor/Panel/EditorWindow.h"
#include "Editor/Profiler/ProfilerDetailsBuilder.h"
#include "Editor/Profiler/ProfilerModules.h"

namespace Hestia
{
    /// @brief PlayとStepで記録した確定フレームを可視化する
    class ProfilerWindow : public EditorWindow
    {
    public:
        ProfilerWindow();

        /// @brief 履歴を直接参照し、選択されたフレームを表示する
        /// @param stepFrameId Stepで提出されるフレームID。通常は0
        /// @return Play中にフレームを選択し、EditorへPause要求を出す場合はtrue
        bool Draw(EditorState state, std::uint64_t stepFrameId);

    private:
        void UpdateView(const Profiler::ReadHistory& history, EditorState state);
        void Navigate(const Profiler::ReadHistory& history);
        void DrawToolbar(const Profiler::ReadHistory& history, std::span<IProfilerModule* const> modules, EditorState state);
        const IProfilerModule* DrawBreakdown(const Profiler::ReadHistory& history,
            std::span<IProfilerModule* const> modules, EditorState state);
        void DrawDetails(const Profiler::ReadHistory& history, const IProfilerModule* selectedModule);

        ProfilerViewState m_view;
        ProfilerGraphHelper m_overview;
        MainThreadModule m_main;
        RenderThreadModule m_render;
        GpuModule m_gpu;
        MemoryModule m_memory;
        EcsModule m_ecs;
        RenderingModule m_rendering;
        CullingModule m_culling;
        ProfilerCpuDetails m_cpuDetails;
        ProfilerDetailsBuilder m_details;
        std::uint64_t m_session = 0;
        std::uint64_t m_detailsFrameId = 0;
        std::uint64_t m_pendingStepFrameId = 0;
        EditorState m_previousState = EditorState::Edit;
        float m_breakdownRatio = 0.56f;
        float m_liveFps = 0.0f;
        float m_estimatedFps = 0.0f;
        double m_nextLiveUpdate = 0.0;
    };
}

#endif // _PROFILER_WINDOW_H_
