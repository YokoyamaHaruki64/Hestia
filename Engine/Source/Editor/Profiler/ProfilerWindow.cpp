/*=============================================================================

 File   : ProfilerWindow.cpp
 Desc   : Profilerのパネル表示とEditor再生状態を連携する

------------------------------------------------------------------------------

 Date   : 2026/12/17
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Editor/Profiler/ProfilerWindow.h"

#include <algorithm>

namespace Hestia
{
    namespace
    {
        constexpr ProfilerSeries OVERVIEW_SERIES[] = {
            { "Frame Time", IM_COL32(229, 231, 235, 255), [](const FrameRecord& frame) -> double
                { return frame.frameTimeMs > 0.0f ? frame.frameTimeMs : std::numeric_limits<double>::quiet_NaN(); } },
            { "Main Work", IM_COL32(86, 180, 233, 255), [](const FrameRecord& frame) -> double { return frame.main.workMs; } },
            { "Render Work", IM_COL32(82, 200, 142, 255), [](const FrameRecord& frame) -> double { return frame.render.workMs; } },
            { "GPU Work", IM_COL32(245, 158, 66, 255), [](const FrameRecord& frame) -> double
                { return frame.HasGpu() ? frame.gpu.workMs : std::numeric_limits<double>::quiet_NaN(); } },
        };

        constexpr double LIVE_UPDATE_SECONDS = 0.225;
    }

    ProfilerWindow::ProfilerWindow() : EditorWindow(EditorWindowKind::Performance, "Performance")
    {
        // 各グラフは全系列を表示して始める
        for (std::size_t index = 0; index < PROFILER_GRAPHS.size(); ++index)
            m_graphs[index].visibleMask = (1u << PROFILER_GRAPHS[index].series.size()) - 1;
    }

    void ProfilerWindow::UpdateView(const Profiler::ReadHistory& history, EditorState state)
    {
        // Play開始のResetで、以前の表示範囲・選択・Live値を無効にする
        const auto session = history.GetSession();
        if (m_session != session)
        {
            m_session = session;
            m_view.viewStart = m_view.viewEnd = 0;
            m_view.selectedFrameId = 0;
            m_view.hoveredFrameId = 0;
            m_view.followLive = true;
            m_detailsFrameId = 0;
            m_pendingStepFrameId = 0;
            m_liveFps = m_estimatedFps = 0.0f;
            m_nextLiveUpdate = 0.0;
        }

        if (state == EditorState::Play && m_previousState != EditorState::Play)
            m_view.followLive = true;
        m_previousState = state;

        const auto oldest = history.GetOldestFrameId();
        const auto newest = history.GetNewestFrameId();
        if (newest == 0)
            return;

        // 計測開始時から履歴容量の幅を取り、Liveでは常に最新フレームを右端に置く
        const auto count = m_view.viewStart == 0 ? HISTORY_SIZE : m_view.GetCount();
        if (state == EditorState::Play && m_view.followLive)
        {
            m_view.SetRange(static_cast<std::int64_t>(newest) - static_cast<std::int64_t>(count) + 1,
                count, oldest, newest);
        }
        else
            m_view.SetRange(static_cast<std::int64_t>(m_view.viewStart), count, oldest, newest);

        // Stepは提出時のIDを選び、Pauseへ入る直前のRenderの遅延提出と区別する
        if (history.Find(m_pendingStepFrameId))
        {
            m_view.selectedFrameId = m_pendingStepFrameId;
            m_view.SetRange(static_cast<std::int64_t>(m_pendingStepFrameId) - static_cast<std::int64_t>(count) + 1,
                count, oldest, newest);
            m_pendingStepFrameId = 0;
            m_nextLiveUpdate = 0.0;
        }
        if (m_pendingStepFrameId < oldest)
            m_pendingStepFrameId = 0;

        if (m_view.selectedFrameId != 0 && !history.Find(m_view.selectedFrameId))
            m_view.selectedFrameId = 0;

        // FrameTimeは次のAppフレームで確定するため、FPSには間隔が揃った最新フレームを使う
        const auto now = ImGui::GetTime();
        if (now >= m_nextLiveUpdate)
        {
            m_nextLiveUpdate = now + LIVE_UPDATE_SECONDS;
            const auto* latest = history.Find(newest);
            const float work = std::max({ latest->main.workMs, latest->render.workMs,
                latest->HasGpu() ? latest->gpu.workMs : 0.0f });
            m_estimatedFps = work > 0.0f ? 1000.0f / work : 0.0f;
            for (auto id = newest; id >= oldest; --id)
            {
                const auto* frame = history.Find(id);
                if (frame && frame->frameTimeMs > 0.0f)
                {
                    m_liveFps = 1000.0f / frame->frameTimeMs;
                    break;
                }
            }
        }
    }

    void ProfilerWindow::Navigate(const Profiler::ReadHistory& history)
    {
        const bool left = ImGui::Shortcut(ImGuiKey_LeftArrow, ImGuiInputFlags_Repeat);
        const bool right = ImGui::Shortcut(ImGuiKey_RightArrow, ImGuiInputFlags_Repeat);
        if (left == right)
            return;

        // 未確定フレームを飛ばし、選択が画面外に出る場合だけ範囲を追従させる
        const auto oldest = static_cast<std::int64_t>(history.GetOldestFrameId());
        const auto newest = static_cast<std::int64_t>(history.GetNewestFrameId());
        const std::int64_t direction = left ? -1 : 1;
        const auto selected = m_view.selectedFrameId != 0 ? static_cast<std::int64_t>(m_view.selectedFrameId)
            : (left ? newest + 1 : oldest - 1);
        for (auto id = selected + direction;
            id >= oldest && id <= newest; id += direction)
        {
            if (!history.Find(static_cast<std::uint64_t>(id)))
                continue;

            m_view.followLive = false;
            m_view.selectedFrameId = static_cast<std::uint64_t>(id);
            auto start = static_cast<std::int64_t>(m_view.viewStart);
            if (id < start)
                start = id;
            else if (id > static_cast<std::int64_t>(m_view.viewEnd))
                start = id - static_cast<std::int64_t>(m_view.GetCount()) + 1;
            m_view.SetRange(start, m_view.GetCount(), oldest, newest);
            break;
        }
    }

    void ProfilerWindow::DrawToolbar(const Profiler::ReadHistory& history, EditorState state)
    {
        if (m_liveFps > 0.0f)
            ImGui::Text("FPS %.1f", m_liveFps);
        else
            ImGui::TextUnformatted("FPS —");
        ImGui::SameLine();
        if (m_estimatedFps > 0.0f)
            ImGui::Text("Estimated FPS %.1f", m_estimatedFps);
        else
            ImGui::TextUnformatted("Estimated FPS —");

        const auto oldest = history.GetOldestFrameId();
        const auto newest = history.GetNewestFrameId();
        if (newest == 0)
            return;

        ImGui::SameLine();
        if (ImGui::Button("Fit History"))
        {
            m_view.SetRange(static_cast<std::int64_t>(oldest), newest - oldest + 1, oldest, newest);
            m_view.followLive = false;
        }
        if (state == EditorState::Play && !m_view.followLive)
        {
            ImGui::SameLine();
            if (ImGui::Button("Live"))
                m_view.followLive = true;
        }

        ImGui::SameLine();
        if (ImGui::Button("Modules"))
            ImGui::OpenPopup("##Modules");
        if (ImGui::BeginPopup("##Modules"))
        {
            for (std::size_t index = 0; index < PROFILER_GRAPHS.size(); ++index)
                ImGui::MenuItem(PROFILER_GRAPHS[index].name, nullptr, &m_graphs[index].visible);
            ImGui::EndPopup();
        }
    }

    std::optional<std::size_t> ProfilerWindow::DrawBreakdown(const Profiler::ReadHistory& history, EditorState state)
    {
        // Live中は最新の確定フレーム、それ以外は選択フレームを全モジュールの凡例に渡す
        const auto legendFrameId = state == EditorState::Play && m_view.followLive
            ? history.GetNewestFrameId() : m_view.selectedFrameId;
        const auto* legendFrame = history.Find(legendFrameId);

        // 子ウィンドウでモジュールの縦スクロールとDetailsの領域を独立させる
        const float available = ImGui::GetContentRegionAvail().y;
        const float height = std::clamp(available * m_breakdownRatio, 45.0f, std::max(45.0f, available - 105.0f));
        std::optional<std::size_t> selected;
        if (ImGui::BeginChild("##Breakdown", { 0.0f, height }, ImGuiChildFlags_Borders))
        {
            for (std::size_t index = 0; index < PROFILER_GRAPHS.size(); ++index)
            {
                if (DrawProfilerGraph(PROFILER_GRAPHS[index], m_graphs[index], history, m_view, static_cast<int>(index), legendFrame))
                    selected = index;
            }
        }
        ImGui::EndChild();

        ImGui::InvisibleButton("##BreakdownSplitter", { std::max(1.0f, ImGui::GetContentRegionAvail().x), 6.0f });
        if (ImGui::IsItemHovered() || ImGui::IsItemActive())
        {
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
            ImGui::GetWindowDrawList()->AddRectFilled(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
                ImGui::GetColorU32(ImGuiCol_SeparatorHovered));
        }
        if (ImGui::IsItemActive() && available > 0.0f)
            m_breakdownRatio = std::clamp((height + ImGui::GetIO().MouseDelta.y) / available, 0.15f, 0.85f);
        return selected;
    }

    void ProfilerWindow::DrawDetails(const Profiler::ReadHistory& history, ProfilerDetailsTab openTab)
    {
        const auto* frame = history.Find(m_view.selectedFrameId);
        if (!frame)
        {
            ImGui::TextDisabled("Select a frame to inspect its details.");
            return;
        }

        ImGui::Text("Details  |  Frame %llu", static_cast<unsigned long long>(frame->frameId));

        if (!ImGui::BeginTabBar("##DetailsTabs"))
            return;

        // Breakdownで選んだグラフの定義が示すタブを開き、詳細を独立した領域で縦スクロールする
        const auto drawTab = [&](const char* label, ProfilerDetailsTab tab, const auto& draw)
        {
            const auto flags = tab != ProfilerDetailsTab::None && tab == openTab ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
            if (!ImGui::BeginTabItem(label, nullptr, flags))
                return;

            if (ImGui::BeginChild("##DetailsBody", { 0.0f, 0.0f }, ImGuiChildFlags_Borders))
                draw();
            ImGui::EndChild();
            ImGui::EndTabItem();
        };

        drawTab("Timeline", ProfilerDetailsTab::Timeline, [&]
        {
            m_cpuDetails.DrawTimeline(*frame, m_details, history);
            DrawRenderingDetails(*frame);
            DrawCullingDetails(*frame);
        });
        drawTab("Hierarchy", ProfilerDetailsTab::None, [&]
        {
            if (m_detailsFrameId != frame->frameId)
            {
                m_details.BuildHierarchy(*frame);
                m_detailsFrameId = frame->frameId;
            }
            m_cpuDetails.DrawHierarchy(m_details);
            DrawRenderingDetails(*frame);
            DrawCullingDetails(*frame);
        });
        drawTab("GPU", ProfilerDetailsTab::Gpu, [&] { m_gpuDetails.Draw(*frame); });
        drawTab("Memory", ProfilerDetailsTab::Memory, [&] { DrawMemoryDetails(*frame); });
        drawTab("ECS", ProfilerDetailsTab::Ecs, [&] { m_ecsDetails.Draw(*frame); });
        ImGui::EndTabBar();
    }

    bool ProfilerWindow::Draw(EditorState state, std::uint64_t stepFrameId)
    {
        if (stepFrameId != 0)
            m_pendingStepFrameId = stepFrameId;

        ImGui::SetNextWindowSize({ 760.0f, 620.0f }, ImGuiCond_FirstUseEver);
        if (!Begin())
        {
            ImGui::End();
            return false;
        }

        // グラフとDetailsは同じ確定範囲を参照する。ロックはDrawが戻るときに解放する
        const Profiler::ReadHistory history;
        UpdateView(history, state);
        DrawToolbar(history, state);
        if (history.GetNewestFrameId() == 0)
        {
            ImGui::TextDisabled("Play to collect frame data.");
            ImGui::End();
            return false;
        }

        Navigate(history);
        m_view.nextHoveredFrameId = 0;
        const bool overviewSelected = m_overview.Draw("##Overview", 105.0f, ProfilerGraphStyle::Overview,
            OVERVIEW_SERIES, 0xF, history, m_view);
        ImGui::Text("Frames %llu – %llu", static_cast<unsigned long long>(m_view.viewStart),
            static_cast<unsigned long long>(m_view.viewEnd));

        // Overviewの凡例は共通のミリ秒スケールと対応させる
        for (const auto& series : OVERVIEW_SERIES)
        {
            ImGui::SameLine();
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(series.color), "%s", series.label);
        }

        const auto selectedGraph = DrawBreakdown(history, state);
        DrawDetails(history, selectedGraph ? PROFILER_GRAPHS[*selectedGraph].opensTab : ProfilerDetailsTab::None);
        m_view.hoveredFrameId = m_view.nextHoveredFrameId;
        ImGui::End();
        return state == EditorState::Play && (overviewSelected || selectedGraph.has_value());
    }
}
