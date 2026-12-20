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

#include <array>
#include <optional>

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
        void DrawToolbar(const Profiler::ReadHistory& history, EditorState state);
        // グラフを描き、クリックでフレームを選んだグラフの添字を返す。選ばなければ空
        std::optional<std::size_t> DrawBreakdown(const Profiler::ReadHistory& history, EditorState state);
        void DrawDetails(const Profiler::ReadHistory& history, ProfilerDetailsTab openTab);

        ProfilerViewState m_view;
        ProfilerGraphHelper m_overview;
        std::array<ProfilerGraphState, PROFILER_GRAPHS.size()> m_graphs; // PROFILER_GRAPHS と同じ並びの表示状態
        ProfilerCpuDetails m_cpuDetails;
        ProfilerGpuDetails m_gpuDetails;
        ProfilerEcsDetails m_ecsDetails;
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
