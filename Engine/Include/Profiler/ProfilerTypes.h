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
#include <string>
#include <vector>

namespace Hestia
{
    inline constexpr std::size_t HISTORY_SIZE = 2000;
    inline constexpr auto NO_PARENT_SCOPE = std::numeric_limits<std::uint16_t>::max();
    inline constexpr auto NO_BREAKDOWN_SECTION = std::numeric_limits<std::uint8_t>::max();
    inline constexpr auto NO_RENDER_STATS = std::numeric_limits<std::size_t>::max();
    using ProfileClock = std::chrono::steady_clock;

    enum class ProfileThreadKind : std::uint8_t { Main, Render };
    enum class MainBreakdownCategory : std::uint8_t
    {
        FixedUpdate, ECS, Script, EditorUI, FrameEnd, Others, RenderWait, Count
    };
    enum class RenderBreakdownCategory : std::uint8_t
    {
        SyncCommands, Culling, BuildSort, RecordSubmit, OverlayRender, Others, GPUWait, Count
    };
    enum class FrameValidFlags : std::uint8_t { Main = 1, Render = 2, Complete = 3 };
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

    struct FrameRecord
    {
        std::uint64_t m_frameId = 0;
        std::uint8_t m_validFlags = 0;
        float m_frameTimeMs = 0.0f;
        ThreadFrameRecord<MainBreakdownCategory> m_main;
        ThreadFrameRecord<RenderBreakdownCategory> m_render;
        std::vector<RenderStats> m_renderStats;
        RenderCounters m_renderTotal;
        CullingCounters m_cullingTotal;

        bool IsComplete() const { return m_validFlags == static_cast<std::uint8_t>(FrameValidFlags::Complete); }
    };
}

#endif // _PROFILER_TYPES_H_
