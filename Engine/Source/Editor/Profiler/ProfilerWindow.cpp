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
                { return frame.m_frameTimeMs > 0.0f ? frame.m_frameTimeMs : std::numeric_limits<double>::quiet_NaN(); } },
            { "Main Work", IM_COL32(86, 180, 233, 255), [](const FrameRecord& frame) -> double { return frame.m_main.m_workMs; } },
            { "Render Work", IM_COL32(82, 200, 142, 255), [](const FrameRecord& frame) -> double { return frame.m_render.m_workMs; } },
            { "GPU Work", IM_COL32(245, 158, 66, 255), [](const FrameRecord& frame) -> double
                { return frame.HasGpu() ? frame.m_gpu.m_workMs : std::numeric_limits<double>::quiet_NaN(); } },
        };

        constexpr double LIVE_UPDATE_SECONDS = 0.225;
        constexpr std::uint64_t DEFAULT_FRAME_COUNT = 240;
    }

    ProfilerWindow::ProfilerWindow() : EditorWindow(EditorWindowKind::Performance, "Performance")
    {
    }

    void ProfilerWindow::UpdateView(const Profiler::ReadHistory& history, EditorState state)
    {
        // Play開始のResetで、以前の表示範囲・選択・Live値を無効にする
        const auto session = history.GetSession();
        if (m_session != session)
        {
            m_session = session;
            m_view.m_viewStart = m_view.m_viewEnd = 0;
            m_view.m_selectedFrameId = 0;
            m_view.m_hoveredFrameId = 0;
            m_view.m_followLive = true;
            m_detailsFrameId = 0;
            m_pendingStepFrameId = 0;
            m_liveFps = m_estimatedFps = 0.0f;
            m_nextLiveUpdate = 0.0;
        }

        if (state == EditorState::Play && m_previousState != EditorState::Play)
            m_view.m_followLive = true;
        m_previousState = state;

        const auto oldest = history.GetOldestFrameId();
        const auto newest = history.GetNewestFrameId();
        if (newest == 0)
            return;

        const auto count = m_view.m_viewStart == 0 ? DEFAULT_FRAME_COUNT : m_view.GetCount();
        // 収集開始直後は履歴件数とともに範囲を広げる
        const auto liveCount = m_view.m_viewStart == oldest && count < DEFAULT_FRAME_COUNT
            ? DEFAULT_FRAME_COUNT : count;
        if (state == EditorState::Play && m_view.m_followLive)
        {
            m_view.SetRange(static_cast<std::int64_t>(newest) - static_cast<std::int64_t>(liveCount) + 1,
                liveCount, oldest, newest);
        }
        else
            m_view.SetRange(static_cast<std::int64_t>(m_view.m_viewStart), count, oldest, newest);

        // Stepは提出時のIDを選び、Pauseへ入る直前のRenderの遅延提出と区別する
        if (history.Find(m_pendingStepFrameId))
        {
            m_view.m_selectedFrameId = m_pendingStepFrameId;
            m_view.SetRange(static_cast<std::int64_t>(m_pendingStepFrameId) - static_cast<std::int64_t>(count) + 1,
                count, oldest, newest);
            m_pendingStepFrameId = 0;
            m_nextLiveUpdate = 0.0;
        }
        if (m_pendingStepFrameId < oldest)
            m_pendingStepFrameId = 0;

        if (m_view.m_selectedFrameId != 0 && !history.Find(m_view.m_selectedFrameId))
            m_view.m_selectedFrameId = 0;

        // FrameTimeは次のAppフレームで確定するため、FPSには間隔が揃った最新フレームを使う
        const auto now = ImGui::GetTime();
        if (now >= m_nextLiveUpdate)
        {
            m_nextLiveUpdate = now + LIVE_UPDATE_SECONDS;
            const auto* latest = history.Find(newest);
            const float work = std::max({ latest->m_main.m_workMs, latest->m_render.m_workMs,
                latest->HasGpu() ? latest->m_gpu.m_workMs : 0.0f });
            m_estimatedFps = work > 0.0f ? 1000.0f / work : 0.0f;
            for (auto id = newest; id >= oldest; --id)
            {
                const auto* frame = history.Find(id);
                if (frame && frame->m_frameTimeMs > 0.0f)
                {
                    m_liveFps = 1000.0f / frame->m_frameTimeMs;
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
        const auto selected = m_view.m_selectedFrameId != 0 ? static_cast<std::int64_t>(m_view.m_selectedFrameId)
            : (left ? newest + 1 : oldest - 1);
        for (auto id = selected + direction;
            id >= oldest && id <= newest; id += direction)
        {
            if (!history.Find(static_cast<std::uint64_t>(id)))
                continue;

            m_view.m_followLive = false;
            m_view.m_selectedFrameId = static_cast<std::uint64_t>(id);
            auto start = static_cast<std::int64_t>(m_view.m_viewStart);
            if (id < start)
                start = id;
            else if (id > static_cast<std::int64_t>(m_view.m_viewEnd))
                start = id - static_cast<std::int64_t>(m_view.GetCount()) + 1;
            m_view.SetRange(start, m_view.GetCount(), oldest, newest);
            break;
        }
    }

    void ProfilerWindow::DrawToolbar(const Profiler::ReadHistory& history,
        std::span<IProfilerModule* const> modules, EditorState state)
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
            m_view.m_followLive = false;
        }
        if (state == EditorState::Play && !m_view.m_followLive)
        {
            ImGui::SameLine();
            if (ImGui::Button("Live"))
                m_view.m_followLive = true;
        }

        ImGui::SameLine();
        if (ImGui::Button("Modules"))
            ImGui::OpenPopup("##Modules");
        if (ImGui::BeginPopup("##Modules"))
        {
            for (auto* module : modules)
            {
                bool visible = module->IsVisible();
                if (ImGui::MenuItem(module->GetName(), nullptr, &visible))
                    module->SetVisible(visible);
            }
            ImGui::EndPopup();
        }
    }

    const IProfilerModule* ProfilerWindow::DrawBreakdown(const Profiler::ReadHistory& history,
        std::span<IProfilerModule* const> modules, EditorState state)
    {
        // Live中は最新の確定フレーム、それ以外は選択フレームを全モジュールの凡例に渡す
        const auto legendFrameId = state == EditorState::Play && m_view.m_followLive
            ? history.GetNewestFrameId() : m_view.m_selectedFrameId;
        const auto* legendFrame = history.Find(legendFrameId);

        // 子ウィンドウでモジュールの縦スクロールとDetailsの領域を独立させる
        const float available = ImGui::GetContentRegionAvail().y;
        const float height = std::clamp(available * m_breakdownRatio, 45.0f, std::max(45.0f, available - 105.0f));
        const IProfilerModule* selected = nullptr;
        if (ImGui::BeginChild("##Breakdown", { 0.0f, height }, ImGuiChildFlags_Borders))
        {
            for (int i = 0; i < static_cast<int>(modules.size()); ++i)
            {
                if (modules[i]->Draw(history, m_view, i, legendFrame))
                    selected = modules[i];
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

    void ProfilerWindow::DrawDetails(const Profiler::ReadHistory& history, const IProfilerModule* selectedModule)
    {
        const auto* frame = history.Find(m_view.m_selectedFrameId);
        if (!frame)
        {
            ImGui::TextDisabled("Select a frame to inspect its details.");
            return;
        }

        ImGui::Text("Details  |  Frame %llu", static_cast<unsigned long long>(frame->m_frameId));

        if (!ImGui::BeginTabBar("##DetailsTabs"))
            return;

        // Breakdownで選んだモジュールのタブを開き、詳細を独立した領域で縦スクロールする
        const auto drawTab = [&](const char* label, const IProfilerModule* module, const auto& draw)
        {
            const auto flags = module && module == selectedModule ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
            if (!ImGui::BeginTabItem(label, nullptr, flags))
                return;

            if (ImGui::BeginChild("##DetailsBody", { 0.0f, 0.0f }, ImGuiChildFlags_Borders))
                draw();
            ImGui::EndChild();
            ImGui::EndTabItem();
        };

        drawTab("Timeline", nullptr, [&]
        {
            m_cpuDetails.DrawTimeline(*frame, m_details, history);
            m_rendering.DrawDetails(*frame);
            m_culling.DrawDetails(*frame);
        });
        drawTab("Hierarchy", nullptr, [&]
        {
            if (m_detailsFrameId != frame->m_frameId)
            {
                m_details.BuildHierarchy(*frame);
                m_detailsFrameId = frame->m_frameId;
            }
            m_cpuDetails.DrawHierarchy(m_details);
            m_rendering.DrawDetails(*frame);
            m_culling.DrawDetails(*frame);
        });
        drawTab("GPU", &m_gpu, [&] { m_gpu.DrawDetails(*frame); });
        drawTab("Memory", &m_memory, [&] { m_memory.DrawDetails(*frame); });
        drawTab("ECS", &m_ecs, [&] { m_ecs.DrawDetails(*frame); });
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
        IProfilerModule* modules[] = { &m_main, &m_render, &m_gpu, &m_rendering, &m_culling, &m_memory, &m_ecs };
        DrawToolbar(history, modules, state);
        if (history.GetNewestFrameId() == 0)
        {
            ImGui::TextDisabled("Play to collect frame data.");
            ImGui::End();
            return false;
        }

        Navigate(history);
        m_view.m_nextHoveredFrameId = 0;
        const bool overviewSelected = m_overview.Draw("##Overview", 105.0f, ProfilerGraphStyle::Overview,
            OVERVIEW_SERIES, 0xF, history, m_view);
        ImGui::Text("Frames %llu – %llu", static_cast<unsigned long long>(m_view.m_viewStart),
            static_cast<unsigned long long>(m_view.m_viewEnd));

        // Overviewの凡例は共通のミリ秒スケールと対応させる
        for (const auto& series : OVERVIEW_SERIES)
        {
            ImGui::SameLine();
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(series.m_color), "%s", series.m_label);
        }

        const auto* selectedModule = DrawBreakdown(history, modules, state);
        DrawDetails(history, selectedModule);
        m_view.m_hoveredFrameId = m_view.m_nextHoveredFrameId;
        ImGui::End();
        return state == EditorState::Play && (overviewSelected || selectedModule != nullptr);
    }
}
