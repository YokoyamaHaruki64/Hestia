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
            { "Draw CPU",       IM_COL32(82, 200, 142, 255) },
            { "Editor UI",      IM_COL32(183, 160, 245, 255) },
            { "GPU Wait",       IM_COL32(255, 107, 107, 255) },
            { "Frame End",      IM_COL32(232, 222, 104, 255) },
        };
        static_assert(std::size(series) == Profiler::SECTION_COUNT);

        const auto position = ImGui::GetMainViewport()->WorkPos;
        ImGui::SetNextWindowPos(ImVec2(position.x + 24.0f, position.y + 24.0f), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(420.0f, 330.0f), ImGuiCond_FirstUseEver);
        if (Begin())
        {
            // 最新の確定フレームから、FPS と FrameTime を同じ値で表示する
            const auto count = Profiler::GetFrameCount();
            const float frameTime = count > 0 ? Profiler::GetFrame(count - 1).m_frameTimeMilliseconds : 0.0f;
            if (frameTime > 0.0f)
                ImGui::Text("FPS: %.1f   FrameTime: %.2f ms", 1000.0f / frameTime, frameTime);
            else
                ImGui::TextUnformatted("FPS: --   FrameTime: -- ms");

            if (ImGui::BeginTable("##ProfilerSeries", 2))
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
                    const auto& sample = Profiler::GetFrame(frame);
                    for (std::size_t index = 0; index < std::size(series); ++index)
                    {
                        if (m_visibleSeries[index])
                            peak = std::max(peak, sample.m_milliseconds[index]);
                    }
                }
                const auto first = Profiler::GetFrame(0).m_number;
                const auto end = first + Profiler::HISTORY_SIZE - 1;
                ImPlot::SetupAxes("Frame", "ms");
                ImPlot::SetupAxisLimits(ImAxis_X1, static_cast<double>(first), static_cast<double>(end), ImPlotCond_Always);
                ImPlot::SetupAxisLimits(ImAxis_Y1, 0, peak * 1.1f, ImPlotCond_Always);

                for (std::size_t index = 0; index < std::size(series); ++index)
                {
                    if (!m_visibleSeries[index])
                        continue;

                    ImPlotSpec spec;
                    spec.LineColor = ImGui::ColorConvertU32ToFloat4(series[index].m_color);
                    spec.LineWeight = 2.0f;
                    ImPlot::PlotLineG(series[index].m_name, [](int frame, void* context)
                    {
                        const auto seriesIndex = *static_cast<const std::size_t*>(context);
                        const auto& sample = Profiler::GetFrame(static_cast<std::size_t>(frame));
                        return ImPlotPoint(static_cast<double>(sample.m_number), sample.m_milliseconds[seriesIndex]);
                    }, &index, static_cast<int>(count), spec);
                }
                ImPlot::EndPlot();
            }
        }
        ImGui::End();
    }
}
