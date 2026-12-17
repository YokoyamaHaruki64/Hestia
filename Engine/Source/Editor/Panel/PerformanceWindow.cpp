/*=============================================================================

 File   : PerformanceWindow.cpp
 Desc   : 確定した Profiler の履歴と、系列ごとの表示状態を管理する。

------------------------------------------------------------------------------

 Date   : 2026/12/06
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Editor/Panel/PerformanceWindow.h"

#include <algorithm>
#include <iterator>
#include "implot.h"

namespace Hestia
{
    void PerformanceWindow::Draw()
    {
        // 設計書の系列順と配色を、チェックボックスと線の両方で使う
        static constexpr struct { const char* m_name; ImU32 m_color; } series[] =
        {
            { "Fixed Update",   IM_COL32(218, 128, 177, 255) },
            { "ECS",            IM_COL32(86, 180, 233, 255) },
            { "Script",         IM_COL32(245, 158, 66, 255) },
            { "Editor UI",      IM_COL32(183, 160, 245, 255) },
            { "Render Wait",    IM_COL32(45, 212, 191, 255) },
            { "Frame End",      IM_COL32(232, 222, 104, 255) },
            { "Draw CPU",       IM_COL32(82, 200, 142, 255) },
            { "Overlay Render", IM_COL32(163, 230, 53, 255) },
            { "GPU Wait",       IM_COL32(255, 107, 107, 255) },
        };
        static_assert(std::size(series) == Profiler::SECTION_COUNT);

        const auto position = ImGui::GetMainViewport()->WorkPos;
        ImGui::SetNextWindowPos(ImVec2(position.x + 24.0f, position.y + 24.0f), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(460.0f, 360.0f), ImGuiCond_FirstUseEver);
        if (Begin())
        {
            // 一時停止中は確定済み履歴のスナップショットを表示し、計測自体は止めない
            if (ImGui::Button(m_paused ? "Resume" : "Pause"))
            {
                m_paused = !m_paused;
                if (m_paused)
                {
                    const auto liveCount = Profiler::GetFrameCount();
                    m_pausedFrames.resize(liveCount);
                    for (std::size_t i = 0; i < liveCount; ++i)
                        m_pausedFrames[i] = Profiler::GetFrame(i);
                }
                else
                    m_pausedFrames.clear();
            }

            const std::size_t count = m_paused ? m_pausedFrames.size() : Profiler::GetFrameCount();
            const auto getFrame = [&](std::size_t index) -> const Profiler::Frame&
            {
                return m_paused ? m_pausedFrames[index] : Profiler::GetFrame(index);
            };

            // 最新の確定フレームから実効値と待機除外の純粋処理時間を表示する
            ImGui::SameLine();
            if (count > 0)
            {
                const auto& latest = getFrame(count - 1);
                const float frameTime = latest.m_frameTimeMilliseconds;
                const auto ms = [&](Profiler::Section section)
                {
                    return latest.m_milliseconds[static_cast<std::size_t>(section)];
                };
                const float mainCpu = ms(Profiler::Section::FixedUpdate) + ms(Profiler::Section::ECS) +
                    ms(Profiler::Section::Script) + ms(Profiler::Section::EditorUI) + ms(Profiler::Section::FrameEnd);
                const float renderCpu = ms(Profiler::Section::DrawCPU) + ms(Profiler::Section::OverlayRender);
                if (frameTime > 0.0f)
                    ImGui::Text("FPS: %.1f  Frame: %.2f ms  Main: %.2f ms  Render: %.2f ms",
                        1000.0f / frameTime, frameTime, mainCpu, renderCpu);
                else
                    ImGui::Text("FPS: --  Frame: -- ms  Main: %.2f ms  Render: %.2f ms", mainCpu, renderCpu);
            }
            else
                ImGui::TextUnformatted("FPS: --  Frame: -- ms  Main: -- ms  Render: -- ms");

            if (ImGui::BeginTable("##ProfilerSeries", 3))
            {
                for (std::size_t index = 0; index < std::size(series); ++index)
                {
                    ImGui::TableNextColumn();
                    ImGui::PushStyleColor(ImGuiCol_Text, series[index].m_color);
                    ImGui::Checkbox(series[index].m_name, &m_visibleSeries[index]);
                    ImGui::PopStyleColor();
                }
                ImGui::EndTable();
            }

            // 履歴から同じフレーム番号を引き、各区間を同じゼロ基準の軸に描く
            if (count > 0 && ImPlot::BeginPlot("##Profiler", ImVec2(-1.0f, -1.0f),
                ImPlotFlags_NoLegend | ImPlotFlags_NoMouseText | ImPlotFlags_NoInputs))
            {
                float peak = 1.0f;
                for (std::size_t frame = 0; frame < count; ++frame)
                {
                    const auto& sample = getFrame(frame);
                    for (std::size_t index = 0; index < std::size(series); ++index)
                    {
                        if (m_visibleSeries[index])
                            peak = std::max(peak, sample.m_milliseconds[index]);
                    }
                }
                const auto first = getFrame(0).m_number;
                const auto end = first + Profiler::HISTORY_SIZE - 1;
                ImPlot::SetupAxes("Frame", "ms");
                ImPlot::SetupAxisLimits(ImAxis_X1, static_cast<double>(first), static_cast<double>(end), ImPlotCond_Always);
                ImPlot::SetupAxisLimits(ImAxis_Y1, 0, peak * 1.1f, ImPlotCond_Always);

                struct PlotContext
                {
                    std::size_t m_seriesIndex;
                    const std::vector<Profiler::Frame>* m_pausedFrames;
                };
                for (std::size_t index = 0; index < std::size(series); ++index)
                {
                    if (!m_visibleSeries[index])
                        continue;

                    PlotContext plotContext{ index, m_paused ? &m_pausedFrames : nullptr };
                    ImPlotSpec spec;
                    spec.LineColor = ImGui::ColorConvertU32ToFloat4(series[index].m_color);
                    spec.LineWeight = 2.0f;
                    ImPlot::PlotLineG(series[index].m_name, [](int frame, void* context)
                    {
                        const auto& info = *static_cast<const PlotContext*>(context);
                        const auto& sample = info.m_pausedFrames
                            ? (*info.m_pausedFrames)[static_cast<std::size_t>(frame)]
                            : Profiler::GetFrame(static_cast<std::size_t>(frame));
                        return ImPlotPoint(static_cast<double>(sample.m_number), sample.m_milliseconds[info.m_seriesIndex]);
                    }, &plotContext, static_cast<int>(count), spec);
                }
                ImPlot::EndPlot();
            }
        }
        ImGui::End();
    }
}
