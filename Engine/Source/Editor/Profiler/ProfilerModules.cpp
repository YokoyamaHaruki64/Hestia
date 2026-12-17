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
#include <cstdio>
#include <numeric>

#include "Editor/Profiler/ProfilerDetailsBuilder.h"

namespace Hestia
{
    namespace
    {
        template<MainBreakdownCategory Category>
        double ReadMain(const FrameRecord& frame)
        {
            return frame.m_main.m_breakdown[static_cast<std::size_t>(Category)];
        }

        template<RenderBreakdownCategory Category>
        double ReadRender(const FrameRecord& frame)
        {
            return frame.m_render.m_breakdown[static_cast<std::size_t>(Category)];
        }

        template<std::uint64_t RenderCounters::*Member>
        double ReadRendering(const FrameRecord& frame)
        {
            return static_cast<double>(frame.m_renderTotal.*Member);
        }

        template<std::uint64_t CullingCounters::*Member>
        double ReadCulling(const FrameRecord& frame)
        {
            return static_cast<double>(frame.m_cullingTotal.*Member);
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
        template<GpuBreakdownCategory Category>
        double ReadGpu(const FrameRecord& frame)
        {
            return frame.HasGpu() ? frame.m_gpu.m_breakdown[static_cast<std::size_t>(Category)]
                : std::numeric_limits<double>::quiet_NaN();
        }

        constexpr ProfilerSeries GPU_SERIES[] = {
            { "Shadow", IM_COL32(190, 141, 229, 255), ReadGpu<GpuBreakdownCategory::Shadow> },
            { "Forward Opaque", IM_COL32(86, 180, 233, 255), ReadGpu<GpuBreakdownCategory::ForwardOpaque> },
            { "Sky", IM_COL32(137, 198, 229, 255), ReadGpu<GpuBreakdownCategory::Sky> },
            { "Forward Transparent", IM_COL32(82, 200, 142, 255), ReadGpu<GpuBreakdownCategory::ForwardTransparent> },
            { "UI", IM_COL32(232, 222, 104, 255), ReadGpu<GpuBreakdownCategory::UI> },
            { "Overlay", IM_COL32(245, 158, 66, 255), ReadGpu<GpuBreakdownCategory::Overlay> },
            { "Others", IM_COL32(165, 175, 186, 255), ReadGpu<GpuBreakdownCategory::Others> },
        };
        constexpr double BYTES_PER_MB = 1024.0 * 1024.0;

        template<std::uint64_t MemoryStats::*Member>
        double ReadMemoryMb(const FrameRecord& frame)
        {
            return frame.Has(FrameValidFlags::Memory)
                ? static_cast<double>(frame.m_memory.*Member) / BYTES_PER_MB
                : std::numeric_limits<double>::quiet_NaN();
        }

        constexpr ProfilerSeries MEMORY_SERIES[] = {
            { "RAM Working Set (MB)", IM_COL32(91, 184, 240, 255), ReadMemoryMb<&MemoryStats::m_ramWorkingSetBytes> },
            { "RAM Private (MB)", IM_COL32(167, 151, 243, 255), ReadMemoryMb<&MemoryStats::m_ramPrivateBytes> },
            { "VRAM Usage (MB)", IM_COL32(105, 207, 147, 255), ReadMemoryMb<&MemoryStats::m_vramUsageBytes> },
            { "GPU Resources", IM_COL32(244, 169, 83, 255), [](const FrameRecord& frame) -> double
                {
                    if (!frame.Has(FrameValidFlags::Memory))
                        return std::numeric_limits<double>::quiet_NaN();
                    const auto& memory = frame.m_memory;
                    return static_cast<double>(memory.m_gpuMeshCount + memory.m_gpuTextureCount +
                        memory.m_gpuMaterialCount + memory.m_psoCount + memory.m_renderTargetCount + memory.m_shadowMapCount);
                } },
        };
        template<std::size_t EcsStats::*Member, std::size_t Divisor = 1>
        double ReadEcs(const FrameRecord& frame)
        {
            return frame.Has(FrameValidFlags::Ecs) ? static_cast<double>(frame.m_ecs.*Member) / Divisor
                : std::numeric_limits<double>::quiet_NaN();
        }

        constexpr ProfilerSeries ECS_SERIES[] = {
            { "Entities", IM_COL32(91, 184, 240, 255), ReadEcs<&EcsStats::m_entityCount> },
            { "Archetypes", IM_COL32(167, 151, 243, 255), ReadEcs<&EcsStats::m_archetypeCount> },
            { "Chunks", IM_COL32(105, 207, 147, 255), ReadEcs<&EcsStats::m_chunkCount> },
            { "Chunk Memory (KB)", IM_COL32(244, 169, 83, 255), ReadEcs<&EcsStats::m_chunkMemoryBytes, 1024> },
            { "Created", IM_COL32(130, 214, 192, 255), ReadEcs<&EcsStats::m_createdCount> },
            { "Destroyed", IM_COL32(232, 133, 181, 255), ReadEcs<&EcsStats::m_destroyedCount> },
            { "Moves", IM_COL32(232, 222, 104, 255), ReadEcs<&EcsStats::m_archetypeMoveCount> },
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

        void DrawHierarchyNode(const ProfilerDetailsBuilder::ThreadDetails& thread, const char* threadName,
            std::size_t index)
        {
            const auto& node = thread.m_nodes[index];
            ImGui::PushID(static_cast<int>(index));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            const auto flags = node.m_children.empty()
                ? ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen : ImGuiTreeNodeFlags_DefaultOpen;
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
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", threadName);

            if (open && !node.m_children.empty())
            {
                for (const auto child : node.m_children)
                    DrawHierarchyNode(thread, threadName, child);
                ImGui::TreePop();
            }
            ImGui::PopID();
        }

        template<std::size_t Size, class Read>
        void DrawStatsTable(const char* id, const FrameRecord& frame, const ProfilerSeries (&series)[Size], Read read)
        {
            if (!ImGui::BeginTable(id, static_cast<int>(Size + 1), TABLE_FLAGS))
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

    bool IProfilerModule::Draw(const Profiler::ReadHistory& history, ProfilerViewState& view, int index,
        const FrameRecord* legendFrame)
    {
        if (!m_visible)
            return false;

        ImGui::PushID(index);
        const bool expanded = ImGui::CollapsingHeader(m_name, ImGuiTreeNodeFlags_DefaultOpen);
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

        // 凡例はフレームの実値を表示し、数値が変わってもチェックボックスのIDを維持する
        const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
        const auto& style = ImGui::GetStyle();
        for (std::size_t i = 0; i < m_series.size(); ++i)
        {
            const auto& series = m_series[i];
            char label[128];
            if (!legendFrame)
                std::snprintf(label, sizeof(label), "%s  —###%s", series.m_label, series.m_label);
            else if (m_style == ProfilerGraphStyle::StackedBars)
                std::snprintf(label, sizeof(label), "%s  %.3f ms###%s",
                    series.m_label, series.m_read(*legendFrame), series.m_label);
            else
                std::snprintf(label, sizeof(label), "%s  %.0f###%s",
                    series.m_label, series.m_read(*legendFrame), series.m_label);

            const float width = ImGui::GetFrameHeight() + style.ItemInnerSpacing.x +
                ImGui::CalcTextSize(label, nullptr, true).x + style.ItemSpacing.x;
            if (i > 0 && ImGui::GetItemRectMax().x + width <= right)
                ImGui::SameLine();

            const auto bit = 1u << i;
            bool enabled = (m_visibleMask & bit) != 0;
            ImGui::PushStyleColor(ImGuiCol_Text, series.m_color);
            if (ImGui::Checkbox(label, &enabled))
                m_visibleMask ^= bit;
            ImGui::PopStyleColor();
        }

        const bool selectFrame = m_graph.Draw("##Graph", m_height, m_style, m_series, m_visibleMask, history, view);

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

    MainThreadModule::MainThreadModule() : IProfilerModule("Main Thread", ProfilerGraphStyle::StackedBars, MAIN_SERIES) {}
    RenderThreadModule::RenderThreadModule() : IProfilerModule("Render Thread", ProfilerGraphStyle::StackedBars, RENDER_SERIES) {}
    GpuModule::GpuModule() : IProfilerModule("GPU", ProfilerGraphStyle::StackedBars, GPU_SERIES) {}
    MemoryModule::MemoryModule() : IProfilerModule("Memory", ProfilerGraphStyle::IndependentLines, MEMORY_SERIES) {}
    EcsModule::EcsModule() : IProfilerModule("ECS", ProfilerGraphStyle::IndependentLines, ECS_SERIES) {}
    RenderingModule::RenderingModule() : IProfilerModule("Rendering", ProfilerGraphStyle::IndependentLines, RENDERING_SERIES) {}
    CullingModule::CullingModule() : IProfilerModule("Culling", ProfilerGraphStyle::CullingLines, CULLING_SERIES) {}

    void EcsModule::DrawDetails(const FrameRecord& frame)
    {
        if (!frame.Has(FrameValidFlags::Ecs))
        {
            ImGui::TextDisabled("ECS statistics unavailable.");
            return;
        }

        // Chunkの確保容量を分母にして、Archetypeごとの充填率を重み付けする
        const auto& stats = frame.m_ecs;
        const auto& archetypes = stats.m_archetypes;
        const auto capacity = std::accumulate(archetypes.begin(), archetypes.end(), std::size_t{ 0 },
            [](std::size_t total, const ArchetypeStats& archetype) { return total + archetype.GetCapacity(); });
        ImGui::Text("Entities %zu  |  Archetypes %zu  |  Chunks %zu  |  %.1f KB  |  Fill %.1f%%",
            stats.m_entityCount, stats.m_archetypeCount, stats.m_chunkCount, stats.m_chunkMemoryBytes / 1024.0,
            capacity ? 100.0 * stats.m_entityCount / capacity : 0.0);
        ImGui::Text("Created %zu  |  Destroyed %zu  |  Moves %zu",
            stats.m_createdCount, stats.m_destroyedCount, stats.m_archetypeMoveCount);

        if (!ImGui::BeginTable("##Archetypes", 6, TABLE_FLAGS | ImGuiTableFlags_Sortable))
            return;
        enum Column { Components, Entities, Chunks, Capacity, FillRate, Memory };
        ImGui::TableSetupColumn("Components", ImGuiTableColumnFlags_WidthStretch, 3.0f);
        ImGui::TableSetupColumn("Entities", ImGuiTableColumnFlags_DefaultSort | ImGuiTableColumnFlags_PreferSortDescending);
        ImGui::TableSetupColumn("Chunks", ImGuiTableColumnFlags_PreferSortDescending);
        ImGui::TableSetupColumn("Capacity", ImGuiTableColumnFlags_PreferSortDescending);
        ImGui::TableSetupColumn("Fill Rate %", ImGuiTableColumnFlags_PreferSortDescending);
        ImGui::TableSetupColumn("Memory (KB)", ImGuiTableColumnFlags_PreferSortDescending);
        ImGui::TableHeadersRow();

        // 履歴を並べ替えず、選択フレームまたは列が変わったときに表示添字を作り直す
        auto* sort = ImGui::TableGetSortSpecs();
        if (m_frameId != frame.m_frameId || (sort && sort->SpecsDirty))
        {
            m_frameId = frame.m_frameId;
            m_sortedArchetypes.resize(archetypes.size());
            std::iota(m_sortedArchetypes.begin(), m_sortedArchetypes.end(), std::size_t{ 0 });
            if (sort && sort->SpecsCount != 0)
            {
                const auto compare = [sort](const auto& left, const auto& right)
                {
                    return sort->Specs[0].SortDirection == ImGuiSortDirection_Ascending ? left < right : right < left;
                };
                std::ranges::stable_sort(m_sortedArchetypes, [&](std::size_t left, std::size_t right)
                {
                    const auto& a = archetypes[left];
                    const auto& b = archetypes[right];
                    switch (sort->Specs[0].ColumnIndex)
                    {
                    case Components: return compare(std::string_view(a.m_label), std::string_view(b.m_label));
                    case Entities: return compare(a.m_entityCount, b.m_entityCount);
                    case Chunks: return compare(a.m_chunkCount, b.m_chunkCount);
                    case Capacity: return compare(a.GetCapacity(), b.GetCapacity());
                    case FillRate: return compare(a.GetFillRate(), b.GetFillRate());
                    case Memory: return compare(a.GetMemoryBytes(), b.GetMemoryBytes());
                    }
                    return false;
                });
                sort->SpecsDirty = false;
            }
        }

        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(m_sortedArchetypes.size()));
        while (clipper.Step())
        {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
            {
                const auto& entry = archetypes[m_sortedArchetypes[i]];
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(entry.m_label);
                ImGui::TableNextColumn();
                ImGui::Text("%zu", entry.m_entityCount);
                ImGui::TableNextColumn();
                ImGui::Text("%zu", entry.m_chunkCount);
                ImGui::TableNextColumn();
                ImGui::Text("%zu", entry.GetCapacity());
                ImGui::TableNextColumn();
                ImGui::Text("%.1f%%", entry.GetFillRate());
                ImGui::TableNextColumn();
                ImGui::Text("%.1f", entry.GetMemoryBytes() / 1024.0);
            }
        }
        ImGui::EndTable();
    }

    void MemoryModule::DrawDetails(const FrameRecord& frame) const
    {
        if (!frame.Has(FrameValidFlags::Memory))
        {
            ImGui::TextDisabled("Memory statistics unavailable.");
            return;
        }

        const auto& memory = frame.m_memory;
        ImGui::Text("RAM  %.1f MB working set  /  %.1f MB private",
            memory.m_ramWorkingSetBytes / BYTES_PER_MB, memory.m_ramPrivateBytes / BYTES_PER_MB);
        if (memory.m_vramBudgetBytes != 0)
            ImGui::Text("VRAM  %.1f / %.1f MB  (%.1f%%)", memory.m_vramUsageBytes / BYTES_PER_MB,
                memory.m_vramBudgetBytes / BYTES_PER_MB, 100.0 * memory.m_vramUsageBytes / memory.m_vramBudgetBytes);
        else
            ImGui::TextDisabled("VRAM budget unavailable");

        if (!ImGui::BeginTable("##MemoryResources", 2, TABLE_FLAGS))
            return;
        ImGui::TableSetupColumn("GPU Resource");
        ImGui::TableSetupColumn("Value");
        ImGui::TableHeadersRow();

        const std::pair<const char*, std::uint64_t> rows[]{
            { "Meshes", memory.m_gpuMeshCount },
            { "Textures", memory.m_gpuTextureCount },
            { "Materials", memory.m_gpuMaterialCount },
            { "PSOs", memory.m_psoCount },
            { "Render Targets", memory.m_renderTargetCount },
            { "Shadow Maps", memory.m_shadowMapCount },
        };
        for (const auto& [name, count] : rows)
        {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(name);
            ImGui::TableNextColumn();
            ImGui::Text("%llu", static_cast<unsigned long long>(count));
        }
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextUnformatted("Upload Buffers");
        ImGui::TableNextColumn();
        ImGui::Text("%.2f MB", memory.m_uploadBufferBytes / BYTES_PER_MB);
        ImGui::EndTable();
    }

    void GpuModule::DrawDetails(const FrameRecord& frame)
    {
        if (!frame.HasGpu())
        {
            ImGui::TextDisabled("GPU timing is pending or unavailable.");
            return;
        }

        // GPUの遅延到着後、選択フレームの表示データを初回だけ作る
        if (m_frameId != frame.m_frameId)
        {
            m_details.BuildGpuDetails(frame);
            m_frameId = frame.m_frameId;
            m_startMs = 0.0;
            m_spanMs = m_details.m_durationMs;
        }

        ImGui::Combo("##GpuDetails", &m_detailMode, "Pass Hierarchy\0GPU Timeline\0");
        if (m_detailMode == 0)
            m_hierarchy.DrawHierarchy(m_details);
        else
            DrawTimeline();
    }

    void GpuModule::DrawTimeline()
    {
        if (m_spanMs <= 0.0)
            return;

        // Ctrl+ホイールでカーソル位置を基準に拡大し、ドラッグでGPU時間軸を移動する
        const auto origin = ImGui::GetCursorScreenPos();
        const float width = std::max(1.0f, ImGui::GetContentRegionAvail().x);
        const float rowHeight = ImGui::GetTextLineHeightWithSpacing();
        const auto lanes = m_details.m_timelineLaneCounts[static_cast<std::size_t>(ProfileThreadKind::Gpu)];
        const float height = rowHeight * static_cast<float>(std::max(1u, lanes));
        ImGui::InvisibleButton("##GpuTimeline", { width, height });
        const auto& io = ImGui::GetIO();
        const bool hovered = ImGui::IsItemHovered();
        if (hovered && io.KeyCtrl && ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY) && io.MouseWheel != 0.0f)
        {
            const auto anchor = std::clamp((io.MousePos.x - origin.x) / width, 0.0f, 1.0f);
            const double span = std::clamp(m_spanMs * std::pow(1.25, -io.MouseWheel),
                std::min(0.02, m_details.m_durationMs), m_details.m_durationMs);
            m_startMs += anchor * (m_spanMs - span);
            m_spanMs = span;
        }
        if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
            m_startMs -= io.MouseDelta.x * m_spanMs / width;
        m_startMs = std::clamp(m_startMs, 0.0, m_details.m_durationMs - m_spanMs);

        // 深さごとの行に区間を配置し、表示範囲外を切り取る
        auto& draw = *ImGui::GetWindowDrawList();
        const ImVec2 limit{ origin.x + width, origin.y + height };
        draw.AddRectFilled(origin, limit, ImGui::GetColorU32(ImGuiCol_FrameBg));
        draw.PushClipRect(origin, limit, true);
        const auto toX = [&](double ms)
        {
            return origin.x + width * static_cast<float>(std::clamp((ms - m_startMs) / m_spanMs, 0.0, 1.0));
        };
        for (const auto& item : m_details.m_timeline)
        {
            const float x1 = toX(item.m_startMs);
            const float x2 = toX(item.m_endMs);
            if (x2 <= x1)
                continue;

            const float y = origin.y + rowHeight * item.m_depth;
            draw.AddRectFilled({ x1, y }, { x2, y + rowHeight - 2.0f }, GPU_SERIES[item.m_section].m_color);
            if (x2 - x1 > ImGui::CalcTextSize(item.m_name.data()).x + 6.0f)
                draw.AddText({ x1 + 3.0f, y }, IM_COL32(15, 23, 32, 255), item.m_name.data());
            if (hovered && io.MousePos.x >= x1 && io.MousePos.x < x2 &&
                io.MousePos.y >= y && io.MousePos.y < y + rowHeight)
                ImGui::SetTooltip("%s  %.3f ms (%.3f - %.3f ms)",
                    item.m_name.data(), item.m_endMs - item.m_startMs, item.m_startMs, item.m_endMs);
        }
        draw.PopClipRect();
        ImGui::Text("%.3f - %.3f ms", m_startMs, m_startMs + m_spanMs);
    }

    void ProfilerCpuDetails::DrawHierarchy(ProfilerDetailsBuilder& details)
    {
        if (!ImGui::BeginTable("##Hierarchy", 7, TABLE_FLAGS | ImGuiTableFlags_Sortable))
            return;

        ImGui::TableSetupColumn("Scope", ImGuiTableColumnFlags_WidthStretch, 2.5f);
        ImGui::TableSetupColumn("Total ms", ImGuiTableColumnFlags_DefaultSort | ImGuiTableColumnFlags_PreferSortDescending);
        ImGui::TableSetupColumn("Self ms", ImGuiTableColumnFlags_PreferSortDescending);
        ImGui::TableSetupColumn("Total %", ImGuiTableColumnFlags_PreferSortDescending);
        ImGui::TableSetupColumn("Self %", ImGuiTableColumnFlags_PreferSortDescending);
        ImGui::TableSetupColumn("Calls", ImGuiTableColumnFlags_PreferSortDescending);
        ImGui::TableSetupColumn("Thread", ImGuiTableColumnFlags_NoSort | ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableHeadersRow();

        // 同じフレームでは列選択を変更した場合にだけ並べ替える
        auto* sort = ImGui::TableGetSortSpecs();
        if (sort && sort->SpecsCount != 0 && (sort->SpecsDirty || m_sortedRevision != details.GetRevision()))
        {
            details.Sort(static_cast<ProfilerDetailsBuilder::SortColumn>(sort->Specs[0].ColumnIndex),
                sort->Specs[0].SortDirection == ImGuiSortDirection_Ascending);
            sort->SpecsDirty = false;
            m_sortedRevision = details.GetRevision();
        }

        // 同名のScopeが別スレッドにあっても、展開状態を個別に保持する
        for (const auto& root : details.m_hierarchyRoots)
        {
            const auto index = static_cast<std::size_t>(root.m_thread);
            constexpr const char* threadNames[]{ "Main", "Render", "GPU" };
            const char* name = threadNames[index];
            ImGui::PushID(static_cast<int>(index));
            DrawHierarchyNode(details.m_threads[index], name, root.m_nodeIndex);
            ImGui::PopID();
        }
        ImGui::EndTable();
    }

    void ProfilerCpuDetails::DrawTimeline(const FrameRecord& frame, ProfilerDetailsBuilder& details,
        const Profiler::ReadHistory& history)
    {
        details.PrepareTimeline(frame, history);
        if (details.m_durationMs <= 0.0)
            return;

        // 選択フレームが変わったときだけ、その実時間範囲を表示する
        if (m_timelineFrameId != frame.m_frameId)
        {
            m_timelineFrameId = frame.m_frameId;
            m_timelineStartMs = 0.0;
            m_timelineSpanMs = details.m_durationMs;
        }

        // スライダーで履歴内の離れた区間にも移動できるようにする
        const double historyStart = details.m_historyStartMs;
        const double historyEnd = details.m_historyEndMs;
        const double lastStart = historyEnd - m_timelineSpanMs;
        m_timelineStartMs = std::clamp(m_timelineStartMs, historyStart, lastStart);
        if (historyStart < lastStart)
        {
            ImGui::SetNextItemWidth(-1.0f);
            ImGui::SliderScalar("##TimelinePosition", ImGuiDataType_Double, &m_timelineStartMs,
                &historyStart, &lastStart, "%.3f ms", ImGuiSliderFlags_AlwaysClamp);
        }

        // 今回の表示範囲と行数を揃え、グラフ上のドラッグは次の描画範囲へ反映する
        const double viewStart = m_timelineStartMs;
        const double viewSpan = m_timelineSpanMs;
        details.UpdateTimelineView(viewStart, viewStart + viewSpan, history);

        const auto mainLanes = std::max(1u, details.m_timelineLaneCounts[0]);
        const auto renderLanes = std::max(1u, details.m_timelineLaneCounts[1]);
        const auto mainRows = mainLanes + 1;
        const auto renderRows = renderLanes + 1;
        const float rowHeight = ImGui::GetTextLineHeightWithSpacing();
        const auto origin = ImGui::GetCursorScreenPos();
        const float width = std::max(1.0f, ImGui::GetContentRegionAvail().x);
        const float height = rowHeight * static_cast<float>(mainRows + renderRows);
        ImGui::InvisibleButton("##Timeline", { width, height });

        // 通常のホイールはDetailsの縦スクロールに使い、Ctrlを押したときだけ拡大縮小する
        const auto& io = ImGui::GetIO();
        const bool hovered = ImGui::IsItemHovered();
        if (hovered && io.KeyCtrl && ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY) && io.MouseWheel != 0.0f)
        {
            const auto anchor = std::clamp((io.MousePos.x - origin.x) / width, 0.0f, 1.0f);
            const double next = std::clamp(m_timelineSpanMs * std::pow(1.25, -io.MouseWheel),
                std::min(0.02, details.m_durationMs), details.m_durationMs);
            m_timelineStartMs += anchor * (m_timelineSpanMs - next);
            m_timelineSpanMs = next;
        }
        if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
            m_timelineStartMs -= io.MouseDelta.x * m_timelineSpanMs / width;
        m_timelineStartMs = std::clamp(m_timelineStartMs, historyStart, historyEnd - m_timelineSpanMs);

        auto& draw = *ImGui::GetWindowDrawList();
        draw.AddRectFilled(origin, { origin.x + width, origin.y + height }, ImGui::GetColorU32(ImGuiCol_FrameBg));
        draw.PushClipRect(origin, { origin.x + width, origin.y + height }, true);
        const auto toX = [&](double time)
        {
            return origin.x + static_cast<float>((time - viewStart) / viewSpan) * width;
        };
        draw.AddText(origin, ImGui::GetColorU32(ImGuiCol_Text), "Main");
        draw.AddText({ origin.x, origin.y + rowHeight * mainRows }, ImGui::GetColorU32(ImGuiCol_Text), "Render");

        const ProfilerDetailsBuilder::TimelineItem* tooltip = nullptr;
        for (const auto& item : details.m_timeline)
        {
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
            ImGui::Text("Frame %llu", static_cast<unsigned long long>(tooltip->m_frameId));
            ImGui::Text("%.3f – %.3f ms (%.3f ms)", tooltip->m_startMs, tooltip->m_endMs,
                tooltip->m_endMs - tooltip->m_startMs);
            ImGui::EndTooltip();
        }
        ImGui::Text("%.3f – %.3f ms", viewStart, viewStart + viewSpan);
    }

    void RenderingModule::DrawDetails(const FrameRecord& frame) const
    {
        ImGui::SeparatorText("Rendering");
        DrawStatsTable("##RenderingStats", frame, RENDERING_SERIES, [&](const RenderStats* stats)
        {
            const auto& c = stats ? stats->m_render : frame.m_renderTotal;
            return std::array{ c.m_drawCalls, c.m_batches, c.m_instances, c.m_triangles, c.m_vertices };
        });
    }

    void CullingModule::DrawDetails(const FrameRecord& frame) const
    {
        ImGui::SeparatorText("Culling");
        DrawStatsTable("##CullingStats", frame, CULLING_SERIES, [&](const RenderStats* stats)
        {
            const auto& c = stats ? stats->m_culling : frame.m_cullingTotal;
            return std::array{ c.m_staticCandidates, c.m_staticVisible, c.m_dynamicCandidates, c.m_dynamicVisible };
        });
    }
}
