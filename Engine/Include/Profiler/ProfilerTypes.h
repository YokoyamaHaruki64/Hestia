/*=============================================================================

 File   : ProfilerTypes.h
 Desc   : フレーム計測と描画統計の参照型

------------------------------------------------------------------------------

 Date   : 2026/12/17
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _PROFILER_TYPES_H_
#define _PROFILER_TYPES_H_

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <vector>

namespace Hestia
{
    inline constexpr std::size_t HISTORY_SIZE = 2000;
    inline constexpr auto NO_PARENT_SCOPE = std::numeric_limits<std::uint16_t>::max();
    inline constexpr auto NO_BREAKDOWN_SECTION = std::numeric_limits<std::uint8_t>::max();
    inline constexpr auto NO_RENDER_STATS = std::numeric_limits<std::size_t>::max();
    using ProfileClock = std::chrono::steady_clock;

    enum class ProfileRecordMode : std::uint8_t { Off, LiveStatsOnly, FullHistory };
    enum class ProfileThreadKind : std::uint8_t { Main, Render, Gpu };
    enum class MainBreakdownCategory : std::uint8_t
    {
        FixedUpdate, ECS, Script, EditorUI, FrameEnd, Others, RenderWait, Count
    };
    enum class RenderBreakdownCategory : std::uint8_t
    {
        SyncCommands, Culling, BuildSort, RecordSubmit, OverlayRender, Others, GPUWait, Count
    };
    enum class GpuBreakdownCategory : std::uint8_t
    {
        Shadow, ForwardOpaque, Sky, ForwardTransparent, UI, Overlay, Others, Count
    };

    enum class FrameValidFlags : std::uint8_t { Main = 1, Render = 2, Complete = 3, Gpu = 4, Memory = 8, Ecs = 16 };
    enum class RenderStatsKind : std::uint8_t { Camera, LightShadow, Pass };

    struct ScopeEvent
    {
        const char* m_name = "";
        ProfileClock::time_point m_start{};
        ProfileClock::time_point m_end{};
        std::uint16_t m_parentIndex = NO_PARENT_SCOPE;
        std::uint16_t m_depth = 0;
        std::uint8_t m_section = NO_BREAKDOWN_SECTION;
    };

    struct RenderCounters
    {
        std::uint64_t m_drawCalls = 0;
        std::uint64_t m_batches = 0;
        std::uint64_t m_instances = 0;
        std::uint64_t m_triangles = 0;
        std::uint64_t m_vertices = 0;

        /// @brief 記録済みの1バッチをインスタンス数込みで加算する
        void AddIndexedDraw(std::uint32_t vertices, std::uint32_t indices, bool triangles, std::uint32_t instances)
        {
            ++m_drawCalls;
            ++m_batches;
            m_instances += instances;
            m_vertices += static_cast<std::uint64_t>(vertices) * instances;
            if (triangles)
                m_triangles += static_cast<std::uint64_t>(indices / 3) * instances;
        }
    };

    struct CullingCounters
    {
        std::uint64_t m_staticCandidates = 0;
        std::uint64_t m_staticVisible = 0;
        std::uint64_t m_dynamicCandidates = 0;
        std::uint64_t m_dynamicVisible = 0;
    };

    struct RenderStats
    {
        std::string m_name;
        RenderStatsKind m_kind = RenderStatsKind::Pass;
        std::size_t m_parentIndex = NO_RENDER_STATS;
        std::uintptr_t m_targetKey = 0;
        RenderCounters m_render;
        CullingCounters m_culling;
    };

    template<class Category>
    struct ThreadFrameRecord
    {
        ProfileClock::time_point m_start{};
        ProfileClock::time_point m_end{};
        std::array<float, static_cast<std::size_t>(Category::Count)> m_breakdown{};
        std::vector<ScopeEvent> m_scopes;
        float m_totalMs = 0.0f;
        float m_workMs = 0.0f;
    };

    struct GpuScopeEvent
    {
        const char* m_name;
        double m_startMs;
        double m_endMs;
        std::uint16_t m_parentIndex;
        std::uint16_t m_depth;
        std::uint8_t m_section;
    };

    struct GpuFrameRecord
    {
        std::array<float, static_cast<std::size_t>(GpuBreakdownCategory::Count)> m_breakdown{};
        std::vector<GpuScopeEvent> m_scopes;
        float m_totalMs = 0.0f;
        float m_workMs = 0.0f;
    };

    struct MemoryStats
    {
        std::uint64_t m_ramWorkingSetBytes = 0;
        std::uint64_t m_ramPrivateBytes = 0;
        std::uint64_t m_vramUsageBytes = 0;
        std::uint64_t m_vramBudgetBytes = 0;
        std::uint64_t m_gpuMeshCount = 0;
        std::uint64_t m_gpuTextureCount = 0;
        std::uint64_t m_gpuMaterialCount = 0;
        std::uint64_t m_psoCount = 0;
        std::uint64_t m_renderTargetCount = 0;
        std::uint64_t m_shadowMapCount = 0;
        std::uint64_t m_uploadBufferBytes = 0;
    };

    struct ArchetypeStats
    {
        const char* m_label = "";
        std::size_t m_entityCount = 0;
        std::size_t m_chunkCount = 0;
        std::size_t m_chunkCapacity = 0;
        std::size_t m_chunkByteSize = 0;

        /// @brief Archetypeが確保済みの全Chunkに格納できるEntity数を返す
        std::size_t GetCapacity() const { return m_chunkCount * m_chunkCapacity; }

        /// @brief 確保済みの全Chunkに対するEntityの充填率を返す
        double GetFillRate() const
        {
            const auto capacity = GetCapacity();
            return capacity ? 100.0 * m_entityCount / capacity : 0.0;
        }

        /// @brief 確保済みの全Chunkの容量をバイト単位で返す
        std::size_t GetMemoryBytes() const { return m_chunkCount * m_chunkByteSize; }
    };

    struct EcsStats
    {
        std::size_t m_entityCount = 0;
        std::size_t m_archetypeCount = 0;
        std::size_t m_chunkCount = 0;
        std::size_t m_chunkMemoryBytes = 0;
        std::size_t m_createdCount = 0;
        std::size_t m_destroyedCount = 0;
        std::size_t m_archetypeMoveCount = 0;
        std::vector<ArchetypeStats> m_archetypes;
    };

    struct LiveStats
    {
        std::uint64_t m_frameId = 0;
        ProfileRecordMode m_mode = ProfileRecordMode::Off;
        float m_frameTimeMs = 0.0f;
        float m_mainWorkMs = 0.0f;
        float m_renderWorkMs = 0.0f;
        std::optional<float> m_gpuWorkMs;
        std::optional<MemoryStats> m_memory;
        RenderCounters m_render;
        CullingCounters m_culling;
        std::uint64_t m_shadowDrawCalls = 0;
        bool m_hasView = false;
    };

    struct FrameRecord
    {
        std::uint64_t m_frameId = 0;
        std::uint8_t m_validFlags = 0;
        float m_frameTimeMs = 0.0f;
        ThreadFrameRecord<MainBreakdownCategory> m_main;
        ThreadFrameRecord<RenderBreakdownCategory> m_render;
        GpuFrameRecord m_gpu;
        MemoryStats m_memory;
        EcsStats m_ecs;
        std::vector<RenderStats> m_renderStats;
        RenderCounters m_renderTotal;
        CullingCounters m_cullingTotal;

        /// @brief MainとRenderが提出済みか返す
        bool IsComplete() const { return Has(FrameValidFlags::Complete); }

        /// @brief GPUが提出済みか返す
        bool HasGpu() const { return Has(FrameValidFlags::Gpu); }

        /// @brief 指定した有効ビットがすべて揃っているか返す
        bool Has(FrameValidFlags flags) const
        {
            const auto mask = static_cast<std::uint8_t>(flags);
            return (m_validFlags & mask) == mask;
        }
    };
}

#endif // _PROFILER_TYPES_H_
