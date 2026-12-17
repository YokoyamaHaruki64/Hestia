/*=============================================================================

 File   : ProfilerModules.cpp
 Desc   : CPU・描画・カリングの内訳と詳細を表示する

------------------------------------------------------------------------------

 Date   : 2026/12/17
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Editor/Profiler/ProfilerModules.h"

#include <algorithm>
#include <cmath>

#include "Editor/Profiler/ProfilerDetailsBuilder.h"

namespace Hestia
{
    namespace
    {
        template<MainBreakdownCategory Category>
        float ReadMain(const FrameRecord& frame)
        {
            return frame.m_main.m_breakdown[static_cast<std::size_t>(Category)];
        }

        template<RenderBreakdownCategory Category>
        float ReadRender(const FrameRecord& frame)
        {
            return frame.m_render.m_breakdown[static_cast<std::size_t>(Category)];
        }

        template<std::uint64_t RenderCounters::*Member>
        float ReadRendering(const FrameRecord& frame)
        {
            return static_cast<float>(frame.m_renderTotal.*Member);
        }

        template<std::uint64_t CullingCounters::*Member>
        float ReadCulling(const FrameRecord& frame)
        {
            return static_cast<float>(frame.m_cullingTotal.*Member);
        }

        constexpr ProfilerSeries MAIN_SERIES[] = {
            { "Fixed Update", IM_COL32(218, 128, 177, 255), ReadMain<MainBreakdownCategory::FixedUpdate> },
            { "ECS", IM_COL32(86, 180, 233, 255), ReadMain<MainBreakdownCategory::ECS> },
            { "Script", IM_COL32(245, 158, 66, 255), ReadMain<MainBreakdownCategory::Script> },
            { "Editor UI", IM_COL32(183, 160, 245, 255), ReadMain<MainBreakdownCategory::EditorUI> },
            { "Frame End", IM_COL32(232, 222, 104, 255), ReadMain<MainBreakdownCategory::FrameEnd> },
            { "Others", IM_COL32(165, 175, 186, 255), ReadMain<MainBreakdownCategory::Others> },
            { "Render Wait", IM_COL32(91, 128, 131, 255), ReadMain<MainBreakdownCategory::RenderWait> },
        };
        constexpr ProfilerSeries RENDER_SERIES[] = {
            { "Sync Commands", IM_COL32(85, 166, 220, 255), ReadRender<RenderBreakdownCategory::SyncCommands> },
            { "Culling", IM_COL32(246, 172, 84, 255), ReadRender<RenderBreakdownCategory::Culling> },
            { "Build / Sort", IM_COL32(197, 151, 227, 255), ReadRender<RenderBreakdownCategory::BuildSort> },
            { "Record / Submit", IM_COL32(82, 200, 142, 255), ReadRender<RenderBreakdownCategory::RecordSubmit> },
            { "Overlay Render", IM_COL32(170, 204, 93, 255), ReadRender<RenderBreakdownCategory::OverlayRender> },
            { "Others", IM_COL32(165, 175, 186, 255), ReadRender<RenderBreakdownCategory::Others> },
            { "GPU Wait", IM_COL32(165, 106, 106, 255), ReadRender<RenderBreakdownCategory::GPUWait> },
        };
        constexpr ProfilerSeries RENDERING_SERIES[] = {
            { "Draw Calls", IM_COL32(91, 184, 240, 255), ReadRendering<&RenderCounters::m_drawCalls> },
            { "Batches", IM_COL32(244, 169, 83, 255), ReadRendering<&RenderCounters::m_batches> },
            { "Instances", IM_COL32(167, 151, 243, 255), ReadRendering<&RenderCounters::m_instances> },
            { "Triangles", IM_COL32(105, 207, 147, 255), ReadRendering<&RenderCounters::m_triangles> },
            { "Vertices", IM_COL32(232, 133, 181, 255), ReadRendering<&RenderCounters::m_vertices> },
        };
        constexpr ProfilerSeries CULLING_SERIES[] = {
            { "Static Candidates", IM_COL32(91, 184, 240, 255), ReadCulling<&CullingCounters::m_staticCandidates> },
            { "Static Visible", IM_COL32(105, 207, 147, 255), ReadCulling<&CullingCounters::m_staticVisible> },
            { "Dynamic Candidates", IM_COL32(244, 169, 83, 255), ReadCulling<&CullingCounters::m_dynamicCandidates> },
            { "Dynamic Visible", IM_COL32(232, 133, 181, 255), ReadCulling<&CullingCounters::m_dynamicVisible> },
        };

        constexpr auto TABLE_FLAGS = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
            ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp;

        void DrawHierarchyNode(const ProfilerDetailsBuilder::ThreadDetails& thread, std::size_t index)
        {
            const auto& node = thread.m_nodes[index];
            ImGui::PushID(static_cast<int>(index));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            const auto flags = node.m_children.empty()
                ? ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen : ImGuiTreeNodeFlags_None;
            const bool open = ImGui::TreeNodeEx("##Scope", flags, "%.*s",
                static_cast<int>(node.m_name.size()), node.m_name.data());
            const double percent = thread.m_totalMs > 0.0 ? 100.0 / thread.m_totalMs : 0.0;
            const double selfMs = std::max(0.0, node.m_selfMs);
            ImGui::TableNextColumn();
            ImGui::Text("%.3f", node.m_totalMs);
            ImGui::TableNextColumn();
            ImGui::Text("%.3f", selfMs);
            ImGui::TableNextColumn();
            ImGui::Text("%.1f", node.m_totalMs * percent);
            ImGui::TableNextColumn();
            ImGui::Text("%.1f", selfMs * percent);
            ImGui::TableNextColumn();
            ImGui::Text("%u", node.m_calls);

            if (open && !node.m_children.empty())
            {
                for (const auto child : node.m_children)
                    DrawHierarchyNode(thread, child);
                ImGui::TreePop();
            }
            ImGui::PopID();
        }

        template<std::size_t Size, class Read>
        void DrawStatsTable(const FrameRecord& frame, const ProfilerSeries (&series)[Size], Read read)
        {
            if (!ImGui::BeginTable("##Stats", static_cast<int>(Size + 1), TABLE_FLAGS))
                return;

            ImGui::TableSetupColumn("View / Pass", ImGuiTableColumnFlags_WidthStretch, 2.0f);
            for (const auto& item : series)
                ImGui::TableSetupColumn(item.m_label);
            ImGui::TableHeadersRow();

            const auto row = [&](const char* name, float indent, const auto& counters)
            {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + indent);
                ImGui::TextUnformatted(name);
                for (const auto value : read(counters))
                {
                    ImGui::TableNextColumn();
                    ImGui::Text("%llu", static_cast<unsigned long long>(value));
                }
            };
            row("All Views", 0.0f, nullptr);

            // 親の深さを先に確定するため、同名でも配列の添字で階層を保持できる
            std::vector<float> indents;
            indents.reserve(frame.m_renderStats.size());
            for (const auto& stats : frame.m_renderStats)
            {
                const auto indent = stats.m_parentIndex == NO_RENDER_STATS
                    ? 0.0f : indents[stats.m_parentIndex] + ImGui::GetStyle().IndentSpacing;
                indents.push_back(indent);
                row(stats.m_name.c_str(), indent, &stats);
            }
            ImGui::EndTable();
        }
    }

    IProfilerModule::IProfilerModule(const char* name, ProfilerGraphStyle style, std::span<const ProfilerSeries> series)
        : m_name(name), m_style(style), m_series(series), m_visibleMask((1u << series.size()) - 1)
    {
    }

    bool IProfilerModule::Draw(const Profiler::ReadHistory& history, ProfilerViewState& view, int index)
    {
        if (!m_visible)
            return false;

        ImGui::PushID(index);
        const bool expanded = ImGui::CollapsingHeader(m_name, ImGuiTreeNodeFlags_DefaultOpen);
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left))
            view.m_selectedModuleIndex = index;
        if (ImGui::BeginPopupContextItem())
        {
            if (ImGui::MenuItem("Hide"))
                m_visible = false;
            ImGui::EndPopup();
        }

        if (!expanded || !m_visible)
        {
            ImGui::PopID();
            return false;
        }

        // 系列の色を凡例と共有し、横幅に応じて凡例を折り返す
        const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
        const auto& style = ImGui::GetStyle();
        for (std::size_t i = 0; i < m_series.size(); ++i)
        {
            const auto& series = m_series[i];
            const float width = ImGui::GetFrameHeight() + style.ItemInnerSpacing.x +
                ImGui::CalcTextSize(series.m_label).x + style.ItemSpacing.x;
            if (i > 0 && ImGui::GetItemRectMax().x + width <= right)
                ImGui::SameLine();

            const auto bit = 1u << i;
            bool enabled = (m_visibleMask & bit) != 0;
            ImGui::PushStyleColor(ImGuiCol_Text, series.m_color);
            if (ImGui::Checkbox(series.m_label, &enabled))
                m_visibleMask ^= bit;
            ImGui::PopStyleColor();
        }

        const bool selectFrame = m_graph.Draw("##Graph", m_height, m_style, m_series, m_visibleMask, history, view);
        if (selectFrame)
            view.m_selectedModuleIndex = index;

        ImGui::InvisibleButton("##Resize", { std::max(1.0f, ImGui::GetContentRegionAvail().x), 5.0f });
        if (ImGui::IsItemHovered() || ImGui::IsItemActive())
        {
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
            ImGui::GetWindowDrawList()->AddRectFilled(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
                ImGui::GetColorU32(ImGuiCol_SeparatorHovered));
        }
        if (ImGui::IsItemActive())
            m_height = std::clamp(m_height + ImGui::GetIO().MouseDelta.y, 40.0f, 380.0f);
        ImGui::PopID();
        return selectFrame;
    }

    ThreadProfilerModule::ThreadProfilerModule(const char* name, ProfileThreadKind thread,
        std::span<const ProfilerSeries> series)
        : IProfilerModule(name, ProfilerGraphStyle::StackedBars, series), m_thread(thread)
    {
    }

    MainThreadModule::MainThreadModule() : ThreadProfilerModule("Main Thread", ProfileThreadKind::Main, MAIN_SERIES) {}
    RenderThreadModule::RenderThreadModule() : ThreadProfilerModule("Render Thread", ProfileThreadKind::Render, RENDER_SERIES) {}
    RenderingModule::RenderingModule() : IProfilerModule("Rendering", ProfilerGraphStyle::IndependentLines, RENDERING_SERIES) {}
    CullingModule::CullingModule() : IProfilerModule("Culling", ProfilerGraphStyle::IndependentLines, CULLING_SERIES) {}

    void ThreadProfilerModule::DrawDetails(const FrameRecord& frame, ProfilerDetailsBuilder& details)
    {
        if (!ImGui::BeginTabBar("##ThreadDetails"))
            return;
        if (ImGui::BeginTabItem("Hierarchy"))
        {
            DrawHierarchy(details);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Timeline"))
        {
            DrawTimeline(frame.m_frameId, details);
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }

    void ThreadProfilerModule::DrawHierarchy(ProfilerDetailsBuilder& details)
    {
        if (!ImGui::BeginTable("##Hierarchy", 6, TABLE_FLAGS | ImGuiTableFlags_Sortable))
            return;

        ImGui::TableSetupColumn("Scope", ImGuiTableColumnFlags_WidthStretch, 2.5f);
        ImGui::TableSetupColumn("Total ms", ImGuiTableColumnFlags_DefaultSort | ImGuiTableColumnFlags_PreferSortDescending);
        ImGui::TableSetupColumn("Self ms", ImGuiTableColumnFlags_PreferSortDescending);
        ImGui::TableSetupColumn("Total %", ImGuiTableColumnFlags_PreferSortDescending);
        ImGui::TableSetupColumn("Self %", ImGuiTableColumnFlags_PreferSortDescending);
        ImGui::TableSetupColumn("Calls", ImGuiTableColumnFlags_PreferSortDescending);
        ImGui::TableHeadersRow();

        // 同じフレームでは列選択を変更した場合にだけ並べ替える
        auto* sort = ImGui::TableGetSortSpecs();
        if (sort && sort->SpecsCount != 0 && (sort->SpecsDirty || m_sortedRevision != details.GetRevision()))
        {
            details.Sort(m_thread, static_cast<ProfilerDetailsBuilder::SortColumn>(sort->Specs[0].ColumnIndex),
                sort->Specs[0].SortDirection == ImGuiSortDirection_Ascending);
            sort->SpecsDirty = false;
            m_sortedRevision = details.GetRevision();
        }

        const auto& thread = details.m_threads[static_cast<std::size_t>(m_thread)];
        for (const auto root : thread.m_roots)
            DrawHierarchyNode(thread, root);
        ImGui::EndTable();
    }

    void ThreadProfilerModule::DrawTimeline(std::uint64_t frameId, const ProfilerDetailsBuilder& details)
    {
        ImGui::Checkbox("All Threads", &m_showAllThreads);
        if (details.m_durationMs <= 0.0)
            return;

        // 両スレッドの共通時間軸を維持し、フレーム選択時には全体へ戻す
        if (m_timelineFrameId != frameId)
        {
            m_timelineFrameId = frameId;
            m_timelineStartMs = 0.0;
            m_timelineSpanMs = details.m_durationMs;
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Fit"))
        {
            m_timelineStartMs = 0.0;
            m_timelineSpanMs = details.m_durationMs;
        }

        const auto mainLanes = std::max(1u, details.m_threads[0].m_laneCount);
        const auto renderLanes = std::max(1u, details.m_threads[1].m_laneCount);
        const auto mainRows = m_showAllThreads || m_thread == ProfileThreadKind::Main ? mainLanes + 1 : 0u;
        const auto renderRows = m_showAllThreads || m_thread == ProfileThreadKind::Render ? renderLanes + 1 : 0u;
        const float rowHeight = ImGui::GetTextLineHeightWithSpacing();
        const auto origin = ImGui::GetCursorScreenPos();
        const float width = std::max(1.0f, ImGui::GetContentRegionAvail().x);
        const float height = rowHeight * static_cast<float>(mainRows + renderRows);
        ImGui::InvisibleButton("##Timeline", { width, height });

        // ホイールはマウス下の時刻を保持し、横ドラッグで表示範囲をパンする
        const auto& io = ImGui::GetIO();
        const bool hovered = ImGui::IsItemHovered();
        if (hovered && ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY) && io.MouseWheel != 0.0f)
        {
            const auto anchor = std::clamp((io.MousePos.x - origin.x) / width, 0.0f, 1.0f);
            const double next = std::clamp(m_timelineSpanMs * std::pow(1.25, -io.MouseWheel),
                std::min(0.02, details.m_durationMs), details.m_durationMs);
            m_timelineStartMs += anchor * (m_timelineSpanMs - next);
            m_timelineSpanMs = next;
        }
        if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
            m_timelineStartMs -= io.MouseDelta.x * m_timelineSpanMs / width;
        m_timelineStartMs = std::clamp(m_timelineStartMs, 0.0, details.m_durationMs - m_timelineSpanMs);

        auto& draw = *ImGui::GetWindowDrawList();
        draw.AddRectFilled(origin, { origin.x + width, origin.y + height }, ImGui::GetColorU32(ImGuiCol_FrameBg));
        draw.PushClipRect(origin, { origin.x + width, origin.y + height }, true);
        const auto toX = [&](double time)
        {
            return origin.x + static_cast<float>((time - m_timelineStartMs) / m_timelineSpanMs) * width;
        };
        if (mainRows != 0)
            draw.AddText(origin, ImGui::GetColorU32(ImGuiCol_Text), "Main");
        if (renderRows != 0)
            draw.AddText({ origin.x, origin.y + rowHeight * mainRows }, ImGui::GetColorU32(ImGuiCol_Text), "Render");

        const ProfilerDetailsBuilder::TimelineItem* tooltip = nullptr;
        for (const auto& item : details.m_timeline)
        {
            if (!m_showAllThreads && item.m_thread != m_thread)
                continue;
            const float x1 = std::max(origin.x, toX(item.m_startMs));
            const float x2 = std::min(origin.x + width, toX(item.m_endMs));
            if (x2 <= x1)
                continue;

            const auto row = item.m_thread == ProfileThreadKind::Main ? 0u : mainRows;
            const float y = origin.y + (row + item.m_depth + 1) * rowHeight;
            const auto& series = item.m_thread == ProfileThreadKind::Main ? MAIN_SERIES : RENDER_SERIES;
            const ImU32 color = item.m_section < std::size(series) ? series[item.m_section].m_color : IM_COL32(115, 135, 154, 255);
            draw.AddRectFilled({ x1, y }, { x2, y + rowHeight - 2.0f }, color);
            if (x2 - x1 > ImGui::CalcTextSize(item.m_name.data()).x + 6.0f)
                draw.AddText({ x1 + 3.0f, y }, IM_COL32(15, 23, 32, 255), item.m_name.data());
            if (hovered && io.MousePos.x >= x1 && io.MousePos.x <= x2 &&
                io.MousePos.y >= y && io.MousePos.y < y + rowHeight)
                tooltip = &item;
        }
        draw.PopClipRect();

        if (tooltip && ImGui::BeginItemTooltip())
        {
            ImGui::TextUnformatted(tooltip->m_name.data());
            ImGui::Text("%.3f – %.3f ms (%.3f ms)", tooltip->m_startMs, tooltip->m_endMs,
                tooltip->m_endMs - tooltip->m_startMs);
            ImGui::EndTooltip();
        }
        ImGui::Text("%.3f – %.3f ms", m_timelineStartMs, m_timelineStartMs + m_timelineSpanMs);
    }

    void RenderingModule::DrawDetails(const FrameRecord& frame, ProfilerDetailsBuilder&)
    {
        DrawStatsTable(frame, RENDERING_SERIES, [&](const RenderStats* stats)
        {
            const auto& c = stats ? stats->m_render : frame.m_renderTotal;
            return std::array{ c.m_drawCalls, c.m_batches, c.m_instances, c.m_triangles, c.m_vertices };
        });
    }

    void CullingModule::DrawDetails(const FrameRecord& frame, ProfilerDetailsBuilder&)
    {
        DrawStatsTable(frame, CULLING_SERIES, [&](const RenderStats* stats)
        {
            const auto& c = stats ? stats->m_culling : frame.m_cullingTotal;
            return std::array{ c.m_staticCandidates, c.m_staticVisible, c.m_dynamicCandidates, c.m_dynamicVisible };
        });
    }
}
