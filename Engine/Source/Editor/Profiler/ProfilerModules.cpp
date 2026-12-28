/*=============================================================================

 File   : ProfilerModules.cpp
 Desc   : Breakdown のグラフの定義の表と、詳細タブを描画する

------------------------------------------------------------------------------

 Date   : 2026/12/17
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Editor/Profiler/ProfilerModules.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <numeric>

#include "Editor/Profiler/ProfilerDetailsBuilder.h"

namespace Hestia
{
    namespace
    {
        template<MainBreakdownCategory Category>
        double ReadMain(const FrameRecord& frame)
        {
            return frame.main.breakdown[static_cast<std::size_t>(Category)];
        }

        template<RenderBreakdownCategory Category>
        double ReadRender(const FrameRecord& frame)
        {
            return frame.render.breakdown[static_cast<std::size_t>(Category)];
        }

        template<std::uint64_t RenderCounters::*Member>
        double ReadRendering(const FrameRecord& frame)
        {
            return static_cast<double>(frame.renderTotal.*Member);
        }

        template<std::uint64_t CullingCounters::*Member>
        double ReadCulling(const FrameRecord& frame)
        {
            return static_cast<double>(frame.cullingTotal.*Member);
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
            { "Frame Setup", IM_COL32(85, 166, 220, 255), ReadRender<RenderBreakdownCategory::FrameSetup> },
            { "Own Pass", IM_COL32(246, 172, 84, 255), ReadRender<RenderBreakdownCategory::OwnPass> },
            { "Submit", IM_COL32(82, 200, 142, 255), ReadRender<RenderBreakdownCategory::Submit> },
            { "Overlay Render", IM_COL32(170, 204, 93, 255), ReadRender<RenderBreakdownCategory::OverlayRender> },
            { "Others", IM_COL32(165, 175, 186, 255), ReadRender<RenderBreakdownCategory::Others> },
            { "Pass Wait", IM_COL32(197, 151, 227, 255), ReadRender<RenderBreakdownCategory::PassWait> },
            { "GPU Wait", IM_COL32(165, 106, 106, 255), ReadRender<RenderBreakdownCategory::GPUWait> },
        };

        template<RenderPassStage Stage>
        double ReadRenderPass(const FrameRecord& frame)
        {
            return frame.renderPasses[static_cast<std::size_t>(Stage)];
        }

        // 全スレッドの合計のため、Render Thread の時間を超えることがある
        constexpr ProfilerSeries RENDER_PASS_SERIES[] = {
            { "Build", IM_COL32(246, 172, 84, 255), ReadRenderPass<RenderPassStage::Build> },
            { "Sort", IM_COL32(197, 151, 227, 255), ReadRenderPass<RenderPassStage::Sort> },
            { "Record", IM_COL32(82, 200, 142, 255), ReadRenderPass<RenderPassStage::Record> },
        };
        template<GpuBreakdownCategory Category>
        double ReadGpu(const FrameRecord& frame)
        {
            return frame.HasGpu() ? frame.gpu.breakdown[static_cast<std::size_t>(Category)]
                : std::numeric_limits<double>::quiet_NaN();
        }

        constexpr ProfilerSeries GPU_SERIES[] = {
            { "Shadow", IM_COL32(190, 141, 229, 255), ReadGpu<GpuBreakdownCategory::Shadow> },
            { "GBuffer", IM_COL32(236, 112, 99, 255), ReadGpu<GpuBreakdownCategory::GBuffer> },
            { "Pre Lighting", IM_COL32(72, 201, 176, 255), ReadGpu<GpuBreakdownCategory::PreLighting> },
            { "Lighting", IM_COL32(247, 201, 72, 255), ReadGpu<GpuBreakdownCategory::Lighting> },
            { "Forward Opaque", IM_COL32(86, 180, 233, 255), ReadGpu<GpuBreakdownCategory::ForwardOpaque> },
            { "Background", IM_COL32(137, 198, 229, 255), ReadGpu<GpuBreakdownCategory::Background> },
            { "Forward Transparent", IM_COL32(82, 200, 142, 255), ReadGpu<GpuBreakdownCategory::ForwardTransparent> },
            { "Post Process", IM_COL32(214, 137, 196, 255), ReadGpu<GpuBreakdownCategory::PostProcess> },
            { "UI", IM_COL32(232, 222, 104, 255), ReadGpu<GpuBreakdownCategory::UI> },
            { "Overlay", IM_COL32(245, 158, 66, 255), ReadGpu<GpuBreakdownCategory::Overlay> },
            { "Others", IM_COL32(165, 175, 186, 255), ReadGpu<GpuBreakdownCategory::Others> },
        };
        constexpr double BYTES_PER_MB = 1024.0 * 1024.0;

        template<std::uint64_t MemoryStats::*Member>
        double ReadMemoryMb(const FrameRecord& frame)
        {
            return frame.Has(FrameValidFlags::Memory)
                ? static_cast<double>(frame.memory.*Member) / BYTES_PER_MB
                : std::numeric_limits<double>::quiet_NaN();
        }

        constexpr ProfilerSeries MEMORY_SERIES[] = {
            { "RAM Working Set (MB)", IM_COL32(91, 184, 240, 255), ReadMemoryMb<&MemoryStats::ramWorkingSetBytes> },
            { "RAM Private (MB)", IM_COL32(167, 151, 243, 255), ReadMemoryMb<&MemoryStats::ramPrivateBytes> },
            { "VRAM Usage (MB)", IM_COL32(105, 207, 147, 255), ReadMemoryMb<&MemoryStats::vramUsageBytes> },
            { "GPU Resources", IM_COL32(244, 169, 83, 255), [](const FrameRecord& frame) -> double
                {
                    if (!frame.Has(FrameValidFlags::Memory))
                        return std::numeric_limits<double>::quiet_NaN();
                    const auto& memory = frame.memory;
                    return static_cast<double>(memory.gpuMeshCount + memory.gpuTextureCount +
                        memory.gpuMaterialCount + memory.psoCount + memory.renderTargetCount + memory.shadowMapCount);
                } },
        };
        template<std::size_t EcsStats::*Member, std::size_t Divisor = 1>
        double ReadEcs(const FrameRecord& frame)
        {
            return frame.Has(FrameValidFlags::Ecs) ? static_cast<double>(frame.ecs.*Member) / Divisor
                : std::numeric_limits<double>::quiet_NaN();
        }

        constexpr ProfilerSeries ECS_SERIES[] = {
            { "Entities", IM_COL32(91, 184, 240, 255), ReadEcs<&EcsStats::entityCount> },
            { "Archetypes", IM_COL32(167, 151, 243, 255), ReadEcs<&EcsStats::archetypeCount> },
            { "Chunks", IM_COL32(105, 207, 147, 255), ReadEcs<&EcsStats::chunkCount> },
            { "Chunk Memory (KB)", IM_COL32(244, 169, 83, 255), ReadEcs<&EcsStats::chunkMemoryBytes, 1024> },
            { "Created", IM_COL32(130, 214, 192, 255), ReadEcs<&EcsStats::createdCount> },
            { "Destroyed", IM_COL32(232, 133, 181, 255), ReadEcs<&EcsStats::destroyedCount> },
            { "Moves", IM_COL32(232, 222, 104, 255), ReadEcs<&EcsStats::archetypeMoveCount> },
        };
        constexpr ProfilerSeries RENDERING_SERIES[] = {
            { "Draw Calls", IM_COL32(91, 184, 240, 255), ReadRendering<&RenderCounters::drawCalls> },
            { "Batches", IM_COL32(244, 169, 83, 255), ReadRendering<&RenderCounters::batches> },
            { "Instances", IM_COL32(167, 151, 243, 255), ReadRendering<&RenderCounters::instances> },
            { "Triangles", IM_COL32(105, 207, 147, 255), ReadRendering<&RenderCounters::triangles> },
            { "Vertices", IM_COL32(232, 133, 181, 255), ReadRendering<&RenderCounters::vertices> },
        };
        constexpr ProfilerSeries CULLING_SERIES[] = {
            { "Static Candidates", IM_COL32(91, 184, 240, 255), ReadCulling<&CullingCounters::staticCandidates> },
            { "Static Visible", IM_COL32(105, 207, 147, 255), ReadCulling<&CullingCounters::staticVisible> },
            { "Dynamic Candidates", IM_COL32(244, 169, 83, 255), ReadCulling<&CullingCounters::dynamicCandidates> },
            { "Dynamic Visible", IM_COL32(232, 133, 181, 255), ReadCulling<&CullingCounters::dynamicVisible> },
        };

        // フレームに帰属するジョブの実行時間 ÷（ワーカー数 × フレーム時間）。前後のフレームと重なると超え得るため100%で切る
        double ReadWorkerUtilization(const FrameRecord& frame)
        {
            if (frame.workers.empty() || frame.frameTimeMs <= 0.0f)
                return std::numeric_limits<double>::quiet_NaN();

            double busyMs = 0.0;
            for (const auto& worker : frame.workers)
                busyMs += worker.busyMs;
            return std::min(100.0, 100.0 * busyMs / (static_cast<double>(frame.workers.size()) * frame.frameTimeMs));
        }

        // 凡例は整数で表示されるため、待ち時間はマイクロ秒で出す
        constexpr ProfilerSeries JOBS_SERIES[] = {
            { "Worker Utilization %", IM_COL32(105, 207, 147, 255), ReadWorkerUtilization },
            { "Main Job Wait (us)", IM_COL32(232, 133, 181, 255), [](const FrameRecord& frame) -> double
                {
                    return frame.jobs.mainJobWaitMs * 1000.0;
                } },
            { "Jobs", IM_COL32(91, 184, 240, 255), [](const FrameRecord& frame) -> double
                {
                    return static_cast<double>(frame.jobs.jobCount);
                } },
        };

        // JobSystemの構成を、比べる計測の条件として見出しに出す
        void DrawJobSystemCaption(const Profiler::ReadHistory& history)
        {
            const auto info = history.GetJobSystemInfo();
            ImGui::TextDisabled("Workers %u  |  Physical cores %u  |  Logical cores %u",
                info.workerCount, info.physicalCores, info.logicalCores);
        }

        constexpr ImU32 WORKER_JOB_COLOR = IM_COL32(105, 207, 147, 255);
        constexpr ImU32 WORKER_OTHER_FRAME_COLOR = IM_COL32(105, 207, 147, 90);  // 選択フレーム以外に帰属するジョブ

        constexpr auto TABLE_FLAGS = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
            ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp;

        void DrawHierarchyNode(const ProfilerDetailsBuilder::ThreadDetails& thread, const char* threadName,
            std::size_t index)
        {
            const auto& node = thread.nodes[index];
            ImGui::PushID(static_cast<int>(index));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            const auto flags = node.children.empty()
                ? ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen : ImGuiTreeNodeFlags_DefaultOpen;
            const bool open = ImGui::TreeNodeEx("##Scope", flags, "%.*s",
                static_cast<int>(node.name.size()), node.name.data());
            const double percent = thread.totalMs > 0.0 ? 100.0 / thread.totalMs : 0.0;
            const double selfMs = std::max(0.0, node.selfMs);
            ImGui::TableNextColumn();
            ImGui::Text("%.3f", node.totalMs);
            ImGui::TableNextColumn();
            ImGui::Text("%.3f", selfMs);
            ImGui::TableNextColumn();
            ImGui::Text("%.1f", node.totalMs * percent);
            ImGui::TableNextColumn();
            ImGui::Text("%.1f", selfMs * percent);
            ImGui::TableNextColumn();
            ImGui::Text("%u", node.calls);
            ImGui::TableNextColumn();
            ImGui::Text("%.3f", node.calls ? node.totalMs / node.calls : 0.0);
            ImGui::TableNextColumn();
            ImGui::Text("%.3f", node.maxMs);
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", threadName);

            if (open && !node.children.empty())
            {
                for (const auto child : node.children)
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
                ImGui::TableSetupColumn(item.label);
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
            indents.reserve(frame.renderStats.size());
            for (const auto& stats : frame.renderStats)
            {
                const auto indent = stats.parentIndex == NO_RENDER_STATS
                    ? 0.0f : indents[stats.parentIndex] + ImGui::GetStyle().IndentSpacing;
                indents.push_back(indent);
                row(stats.name.c_str(), indent, &stats);
            }
            ImGui::EndTable();
        }
    }

    const std::array<ProfilerGraph, 9> PROFILER_GRAPHS{ {
        { "Main Thread", ProfilerGraphStyle::StackedBars, MAIN_SERIES, ProfilerDetailsTab::None },
        { "Render Thread", ProfilerGraphStyle::StackedBars, RENDER_SERIES, ProfilerDetailsTab::None },
        { "Render Passes", ProfilerGraphStyle::StackedBars, RENDER_PASS_SERIES, ProfilerDetailsTab::Timeline },
        { "GPU", ProfilerGraphStyle::StackedBars, GPU_SERIES, ProfilerDetailsTab::Gpu },
        { "Rendering", ProfilerGraphStyle::IndependentLines, RENDERING_SERIES, ProfilerDetailsTab::None },
        { "Culling", ProfilerGraphStyle::CullingLines, CULLING_SERIES, ProfilerDetailsTab::None },
        { "Memory", ProfilerGraphStyle::IndependentLines, MEMORY_SERIES, ProfilerDetailsTab::Memory },
        { "ECS", ProfilerGraphStyle::IndependentLines, ECS_SERIES, ProfilerDetailsTab::Ecs },
        { "Jobs", ProfilerGraphStyle::IndependentLines, JOBS_SERIES, ProfilerDetailsTab::Timeline, DrawJobSystemCaption },
    } };

    bool DrawProfilerGraph(const ProfilerGraph& definition, ProfilerGraphState& state,
        const Profiler::ReadHistory& history, ProfilerViewState& view, int index, const FrameRecord* legendFrame)
    {
        if (!state.visible)
            return false;

        ImGui::PushID(index);
        const bool expanded = ImGui::CollapsingHeader(definition.name, ImGuiTreeNodeFlags_DefaultOpen);
        if (ImGui::BeginPopupContextItem())
        {
            if (ImGui::MenuItem("Hide"))
                state.visible = false;
            ImGui::EndPopup();
        }

        if (!expanded || !state.visible)
        {
            ImGui::PopID();
            return false;
        }

        if (definition.drawCaption)
            definition.drawCaption(history);

        // 凡例はフレームの実値を表示し、数値が変わってもチェックボックスのIDを維持する
        const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
        const auto& style = ImGui::GetStyle();
        for (std::size_t i = 0; i < definition.series.size(); ++i)
        {
            const auto& series = definition.series[i];
            // 値のない系列（GPU の計測が届いていないフレームなど）は NaN を表示せず — にする
            char label[128];
            const double value = legendFrame ? series.read(*legendFrame) : std::numeric_limits<double>::quiet_NaN();
            if (!std::isfinite(value))
                std::snprintf(label, sizeof(label), "%s  —###%s", series.label, series.label);
            else if (definition.style == ProfilerGraphStyle::StackedBars)
                std::snprintf(label, sizeof(label), "%s  %.3f ms###%s", series.label, value, series.label);
            else
                std::snprintf(label, sizeof(label), "%s  %.0f###%s", series.label, value, series.label);

            const float width = ImGui::GetFrameHeight() + style.ItemInnerSpacing.x +
                ImGui::CalcTextSize(label, nullptr, true).x + style.ItemSpacing.x;
            if (i > 0 && ImGui::GetItemRectMax().x + width <= right)
                ImGui::SameLine();

            const auto bit = 1u << i;
            bool enabled = (state.visibleMask & bit) != 0;
            ImGui::PushStyleColor(ImGuiCol_Text, series.color);
            if (ImGui::Checkbox(label, &enabled))
                state.visibleMask ^= bit;
            ImGui::PopStyleColor();
        }

        const bool selectFrame = state.graph.Draw("##Graph", state.height, definition.style, definition.series, state.visibleMask, history, view);

        ImGui::InvisibleButton("##Resize", { std::max(1.0f, ImGui::GetContentRegionAvail().x), 5.0f });
        if (ImGui::IsItemHovered() || ImGui::IsItemActive())
        {
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
            ImGui::GetWindowDrawList()->AddRectFilled(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
                ImGui::GetColorU32(ImGuiCol_SeparatorHovered));
        }
        if (ImGui::IsItemActive())
            state.height = std::clamp(state.height + ImGui::GetIO().MouseDelta.y, 40.0f, 380.0f);
        ImGui::PopID();
        return selectFrame;
    }

    void ProfilerEcsDetails::Draw(const FrameRecord& frame)
    {
        if (!frame.Has(FrameValidFlags::Ecs))
        {
            ImGui::TextDisabled("ECS statistics unavailable.");
            return;
        }

        // Chunkの確保容量を分母にして、Archetypeごとの充填率を重み付けする
        const auto& stats = frame.ecs;
        const auto& archetypes = stats.archetypes;
        const auto capacity = std::accumulate(archetypes.begin(), archetypes.end(), std::size_t{ 0 },
            [](std::size_t total, const ArchetypeStats& archetype) { return total + archetype.GetCapacity(); });
        ImGui::Text("Entities %zu  |  Archetypes %zu  |  Chunks %zu  |  %.1f KB  |  Fill %.1f%%",
            stats.entityCount, stats.archetypeCount, stats.chunkCount, stats.chunkMemoryBytes / 1024.0,
            capacity ? 100.0 * stats.entityCount / capacity : 0.0);
        ImGui::Text("Created %zu  |  Destroyed %zu  |  Moves %zu",
            stats.createdCount, stats.destroyedCount, stats.archetypeMoveCount);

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
        if (m_frameId != frame.frameId || (sort && sort->SpecsDirty))
        {
            m_frameId = frame.frameId;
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
                    case Components: return compare(std::string_view(a.label), std::string_view(b.label));
                    case Entities: return compare(a.entityCount, b.entityCount);
                    case Chunks: return compare(a.chunkCount, b.chunkCount);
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
                ImGui::TextUnformatted(entry.label);
                ImGui::TableNextColumn();
                ImGui::Text("%zu", entry.entityCount);
                ImGui::TableNextColumn();
                ImGui::Text("%zu", entry.chunkCount);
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

    void DrawMemoryDetails(const FrameRecord& frame)
    {
        if (!frame.Has(FrameValidFlags::Memory))
        {
            ImGui::TextDisabled("Memory statistics unavailable.");
            return;
        }

        const auto& memory = frame.memory;
        ImGui::Text("RAM  %.1f MB working set  /  %.1f MB private",
            memory.ramWorkingSetBytes / BYTES_PER_MB, memory.ramPrivateBytes / BYTES_PER_MB);
        if (memory.vramBudgetBytes != 0)
            ImGui::Text("VRAM  %.1f / %.1f MB  (%.1f%%)", memory.vramUsageBytes / BYTES_PER_MB,
                memory.vramBudgetBytes / BYTES_PER_MB, 100.0 * memory.vramUsageBytes / memory.vramBudgetBytes);
        else
            ImGui::TextDisabled("VRAM budget unavailable");

        if (!ImGui::BeginTable("##MemoryResources", 2, TABLE_FLAGS))
            return;
        ImGui::TableSetupColumn("GPU Resource");
        ImGui::TableSetupColumn("Value");
        ImGui::TableHeadersRow();

        const std::pair<const char*, std::uint64_t> rows[]{
            { "Meshes", memory.gpuMeshCount },
            { "Textures", memory.gpuTextureCount },
            { "Materials", memory.gpuMaterialCount },
            { "PSOs", memory.psoCount },
            { "Render Targets", memory.renderTargetCount },
            { "Shadow Maps", memory.shadowMapCount },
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
        ImGui::Text("%.2f MB", memory.uploadBufferBytes / BYTES_PER_MB);
        ImGui::EndTable();
    }

    void ProfilerGpuDetails::Draw(const FrameRecord& frame)
    {
        if (!frame.HasGpu())
        {
            ImGui::TextDisabled("GPU timing is pending or unavailable.");
            return;
        }

        // GPUの遅延到着後、選択フレームの表示データを初回だけ作る
        if (m_frameId != frame.frameId)
        {
            m_details.BuildGpuDetails(frame);
            m_frameId = frame.frameId;
            m_startMs = 0.0;
            m_spanMs = m_details.GetResult().durationMs;
        }

        ImGui::Combo("##GpuDetails", &m_detailMode, "Pass Hierarchy\0GPU Timeline\0");
        if (m_detailMode == 0)
            m_hierarchy.DrawHierarchy(m_details);
        else
            DrawTimeline();
    }

    void ProfilerGpuDetails::DrawTimeline()
    {
        if (m_spanMs <= 0.0)
            return;

        // Ctrl+ホイールでカーソル位置を基準に拡大し、ドラッグでGPU時間軸を移動する
        const auto origin = ImGui::GetCursorScreenPos();
        const float width = std::max(1.0f, ImGui::GetContentRegionAvail().x);
        const float rowHeight = ImGui::GetTextLineHeightWithSpacing();
        const auto lanes = m_details.GetResult().timelineLaneCounts[static_cast<std::size_t>(ProfileThreadKind::Gpu)];
        const float height = rowHeight * static_cast<float>(std::max(1u, lanes));
        ImGui::InvisibleButton("##GpuTimeline", { width, height });
        const auto& io = ImGui::GetIO();
        const bool hovered = ImGui::IsItemHovered();
        if (hovered && io.KeyCtrl && ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY) && io.MouseWheel != 0.0f)
        {
            const auto anchor = std::clamp((io.MousePos.x - origin.x) / width, 0.0f, 1.0f);
            const double span = std::clamp(m_spanMs * std::pow(1.25, -io.MouseWheel),
                std::min(0.02, m_details.GetResult().durationMs), m_details.GetResult().durationMs);
            m_startMs += anchor * (m_spanMs - span);
            m_spanMs = span;
        }
        if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
            m_startMs -= io.MouseDelta.x * m_spanMs / width;
        m_startMs = std::clamp(m_startMs, 0.0, m_details.GetResult().durationMs - m_spanMs);

        // 深さごとの行に区間を配置し、表示範囲外を切り取る
        auto& draw = *ImGui::GetWindowDrawList();
        const ImVec2 limit{ origin.x + width, origin.y + height };
        draw.AddRectFilled(origin, limit, ImGui::GetColorU32(ImGuiCol_FrameBg));
        draw.PushClipRect(origin, limit, true);
        const auto toX = [&](double ms)
        {
            return origin.x + width * static_cast<float>(std::clamp((ms - m_startMs) / m_spanMs, 0.0, 1.0));
        };
        for (const auto& item : m_details.GetResult().timeline)
        {
            const float x1 = toX(item.startMs);
            const float x2 = toX(item.endMs);
            if (x2 <= x1)
                continue;

            const float y = origin.y + rowHeight * item.depth;
            draw.AddRectFilled({ x1, y }, { x2, y + rowHeight - 2.0f }, GPU_SERIES[item.section].color);
            if (x2 - x1 > ImGui::CalcTextSize(item.name.data()).x + 6.0f)
                draw.AddText({ x1 + 3.0f, y }, IM_COL32(15, 23, 32, 255), item.name.data());
            if (hovered && io.MousePos.x >= x1 && io.MousePos.x < x2 &&
                io.MousePos.y >= y && io.MousePos.y < y + rowHeight)
                ImGui::SetTooltip("%s  %.3f ms (%.3f - %.3f ms)",
                    item.name.data(), item.endMs - item.startMs, item.startMs, item.endMs);
        }
        draw.PopClipRect();
        ImGui::Text("%.3f - %.3f ms", m_startMs, m_startMs + m_spanMs);
    }

    void ProfilerCpuDetails::DrawHierarchy(ProfilerDetailsBuilder& details)
    {
        // 列の並びはProfilerDetailsBuilder::SortColumnと一致させる
        if (!ImGui::BeginTable("##Hierarchy", 9, TABLE_FLAGS | ImGuiTableFlags_Sortable))
            return;

        ImGui::TableSetupColumn("Scope", ImGuiTableColumnFlags_WidthStretch, 2.5f);
        ImGui::TableSetupColumn("Total ms", ImGuiTableColumnFlags_DefaultSort | ImGuiTableColumnFlags_PreferSortDescending);
        ImGui::TableSetupColumn("Self ms", ImGuiTableColumnFlags_PreferSortDescending);
        ImGui::TableSetupColumn("Total %", ImGuiTableColumnFlags_PreferSortDescending);
        ImGui::TableSetupColumn("Self %", ImGuiTableColumnFlags_PreferSortDescending);
        ImGui::TableSetupColumn("Calls", ImGuiTableColumnFlags_PreferSortDescending);
        ImGui::TableSetupColumn("Avg ms", ImGuiTableColumnFlags_PreferSortDescending);
        ImGui::TableSetupColumn("Max ms", ImGuiTableColumnFlags_PreferSortDescending);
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
        for (const auto& root : details.GetResult().hierarchyRoots)
        {
            const auto index = static_cast<std::size_t>(root.thread);
            constexpr const char* threadNames[]{ "Main", "Render", "GPU", "Workers" };
            const char* name = threadNames[index];
            ImGui::PushID(static_cast<int>(index));
            DrawHierarchyNode(details.GetResult().threads[index], name, root.nodeIndex);
            ImGui::PopID();
        }
        ImGui::EndTable();
    }

    void ProfilerCpuDetails::DrawTimeline(const FrameRecord& frame, ProfilerDetailsBuilder& details,
        const Profiler::ReadHistory& history)
    {
        details.PrepareTimeline(frame, history);
        if (details.GetResult().durationMs <= 0.0)
            return;

        // 選択フレームが変わったときだけ、その実時間範囲を表示する
        if (m_timelineFrameId != frame.frameId)
        {
            m_timelineFrameId = frame.frameId;
            m_timelineStartMs = 0.0;
            m_timelineSpanMs = details.GetResult().durationMs;
        }

        // スライダーで履歴内の離れた区間にも移動できるようにする
        const double historyStart = details.GetResult().historyStartMs;
        const double historyEnd = details.GetResult().historyEndMs;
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

        // スレッドごとに見出しの1行と深さの分の行を取り、ワーカーはRenderの下に1人ずつ並べる
        const auto& result = details.GetResult();
        const auto mainRows = std::max(1u, result.timelineLaneCounts[0]) + 1;
        const auto renderRows = std::max(1u, result.timelineLaneCounts[1]) + 1;
        std::vector<std::uint32_t> workerRowStarts(result.workerLaneCounts.size());
        auto totalRows = mainRows + renderRows;
        for (std::size_t i = 0; i < workerRowStarts.size(); ++i)
        {
            workerRowStarts[i] = totalRows;
            totalRows += std::max(1u, result.workerLaneCounts[i]) + 1;
        }
        const float rowHeight = ImGui::GetTextLineHeightWithSpacing();
        const auto origin = ImGui::GetCursorScreenPos();
        const float width = std::max(1.0f, ImGui::GetContentRegionAvail().x);
        const float height = rowHeight * static_cast<float>(totalRows);
        ImGui::InvisibleButton("##Timeline", { width, height });

        // 通常のホイールはDetailsの縦スクロールに使い、Ctrlを押したときだけ拡大縮小する
        const auto& io = ImGui::GetIO();
        const bool hovered = ImGui::IsItemHovered();
        if (hovered && io.KeyCtrl && ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY) && io.MouseWheel != 0.0f)
        {
            const auto anchor = std::clamp((io.MousePos.x - origin.x) / width, 0.0f, 1.0f);
            const double next = std::clamp(m_timelineSpanMs * std::pow(1.25, -io.MouseWheel),
                std::min(0.02, details.GetResult().durationMs), details.GetResult().durationMs);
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
        for (std::size_t i = 0; i < workerRowStarts.size(); ++i)
        {
            char label[32];
            std::snprintf(label, sizeof(label), "Worker %zu", i + 1);
            draw.AddText({ origin.x, origin.y + rowHeight * workerRowStarts[i] }, ImGui::GetColorU32(ImGuiCol_Text), label);
        }

        const ProfilerDetailsBuilder::TimelineItem* tooltip = nullptr;
        for (const auto& item : result.timeline)
        {
            const float x1 = std::max(origin.x, toX(item.startMs));
            const float x2 = std::min(origin.x + width, toX(item.endMs));
            if (x2 <= x1)
                continue;

            // ワーカーは前後のフレームのジョブも並ぶため、選択フレーム以外に帰属するジョブを薄く描く
            std::uint32_t row = 0;
            ImU32 color = 0;
            if (item.thread == ProfileThreadKind::Worker)
            {
                row = workerRowStarts[item.worker];
                color = item.frameId == frame.frameId ? WORKER_JOB_COLOR : WORKER_OTHER_FRAME_COLOR;
            }
            else
            {
                row = item.thread == ProfileThreadKind::Main ? 0u : mainRows;
                const auto& series = item.thread == ProfileThreadKind::Main ? MAIN_SERIES : RENDER_SERIES;
                color = item.section < std::size(series) ? series[item.section].color : IM_COL32(115, 135, 154, 255);
            }
            const float y = origin.y + (row + item.depth + 1) * rowHeight;
            draw.AddRectFilled({ x1, y }, { x2, y + rowHeight - 2.0f }, color);
            if (x2 - x1 > ImGui::CalcTextSize(item.name.data()).x + 6.0f)
                draw.AddText({ x1 + 3.0f, y }, IM_COL32(15, 23, 32, 255), item.name.data());
            if (hovered && io.MousePos.x >= x1 && io.MousePos.x <= x2 &&
                io.MousePos.y >= y && io.MousePos.y < y + rowHeight)
                tooltip = &item;
        }
        draw.PopClipRect();

        if (tooltip && ImGui::BeginItemTooltip())
        {
            ImGui::TextUnformatted(tooltip->name.data());
            ImGui::Text("Frame %llu", static_cast<unsigned long long>(tooltip->frameId));
            ImGui::Text("%.3f – %.3f ms (%.3f ms)", tooltip->startMs, tooltip->endMs,
                tooltip->endMs - tooltip->startMs);
            if (tooltip->hasJobInfo)
            {
                ImGui::Text("Queue wait %.3f ms", tooltip->queueWaitMs);
                ImGui::TextUnformatted(tooltip->stolen ? "Stolen from another worker" : "From own queue");
            }
            ImGui::EndTooltip();
        }
        ImGui::Text("%.3f – %.3f ms", viewStart, viewStart + viewSpan);
    }

    void DrawRenderingDetails(const FrameRecord& frame)
    {
        ImGui::SeparatorText("Rendering");
        DrawStatsTable("##RenderingStats", frame, RENDERING_SERIES, [&](const RenderStats* stats)
        {
            const auto& c = stats ? stats->render : frame.renderTotal;
            return std::array{ c.drawCalls, c.batches, c.instances, c.triangles, c.vertices };
        });
    }

    void DrawCullingDetails(const FrameRecord& frame)
    {
        ImGui::SeparatorText("Culling");
        DrawStatsTable("##CullingStats", frame, CULLING_SERIES, [&](const RenderStats* stats)
        {
            const auto& c = stats ? stats->culling : frame.cullingTotal;
            return std::array{ c.staticCandidates, c.staticVisible, c.dynamicCandidates, c.dynamicVisible };
        });
    }
}
