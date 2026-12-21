/*=============================================================================

 File   : ProfilerModules.h
 Desc   : Breakdown のグラフの定義の表と、詳細タブの描画を定義する

------------------------------------------------------------------------------

 Date   : 2026/12/17
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _PROFILER_MODULES_H_
#define _PROFILER_MODULES_H_

#include <array>
#include <span>

#include "Editor/Profiler/ProfilerGraphHelper.h"
#include "Editor/Profiler/ProfilerDetailsBuilder.h"

namespace Hestia
{
    /// @brief 全CPUスレッドのHierarchyとTimelineを描画する
    class ProfilerCpuDetails
    {
    public:
        /// @brief 選択フレームのHierarchyを両スレッド共通の表に描画する
        void DrawHierarchy(ProfilerDetailsBuilder& details);

        /// @brief 履歴上を移動できるTimelineに両スレッドを描画する
        void DrawTimeline(const FrameRecord& frame, ProfilerDetailsBuilder& details, const Profiler::ReadHistory& history);

    private:
        std::uint64_t m_sortedRevision = 0;
        std::uint64_t m_timelineFrameId = 0;
        double m_timelineStartMs = 0.0;
        double m_timelineSpanMs = 0.0;
    };

    /// @brief Breakdown のグラフで選んだ時に開く詳細タブ
    enum class ProfilerDetailsTab { None, Timeline, Gpu, Memory, Ecs };

    /// @brief Breakdown のグラフの定義。グラフごとに違うのは名前・描き方・系列・見出しの補足だけ
    struct ProfilerGraph
    {
        const char* name;
        ProfilerGraphStyle style;
        std::span<const ProfilerSeries> series;
        ProfilerDetailsTab opensTab;                    // グラフで選んだ時に開く詳細タブ
        void (*drawCaption)(const Profiler::ReadHistory& history) = nullptr;    // 凡例の前に描く補足。nullptrは描かない
    };

    /// @brief Breakdown のグラフの一覧。表示する順に並べる。グラフを足す時は系列の配列とこの表の 1 行だけを足す
    extern const std::array<ProfilerGraph, 9> PROFILER_GRAPHS;

    /// @brief グラフごとの表示状態。ProfilerWindow が表と同じ数だけ持つ
    struct ProfilerGraphState
    {
        ProfilerGraphHelper graph;
        std::uint32_t visibleMask = 0;                  // 表示する系列のビット
        float height = 90.0f;
        bool visible = true;
    };

    /// @brief グラフの見出し・凡例・本体を描画する
    /// @param legendFrame 凡例に表示する確定フレーム。選択がない場合は nullptr
    /// @return グラフのクリックで履歴フレームを選択した場合は true
    bool DrawProfilerGraph(const ProfilerGraph& definition, ProfilerGraphState& state,
        const Profiler::ReadHistory& history, ProfilerViewState& view, int index, const FrameRecord* legendFrame);

    /// @brief 選択フレームの Pass Hierarchy または GPU Timeline を描画する
    class ProfilerGpuDetails
    {
    public:
        void Draw(const FrameRecord& frame);

    private:
        void DrawTimeline();

        ProfilerCpuDetails m_hierarchy;
        ProfilerDetailsBuilder m_details;
        std::uint64_t m_frameId = 0;
        int m_detailMode = 0;
        double m_startMs = 0.0;
        double m_spanMs = 0.0;
    };

    /// @brief 選択フレームの ECS の構造統計と Archetype を表示する
    class ProfilerEcsDetails
    {
    public:
        void Draw(const FrameRecord& frame);

    private:
        std::vector<std::size_t> m_sortedArchetypes;
        std::uint64_t m_frameId = 0;
    };

    /// @brief 選択フレームの RAM・VRAM と GPU 管理資源を表示する
    void DrawMemoryDetails(const FrameRecord& frame);
    /// @brief 選択フレームの描画の統計を全ビューとパス単位で描画する
    void DrawRenderingDetails(const FrameRecord& frame);
    /// @brief 選択フレームのカリングの統計を全ビューとパス単位で描画する
    void DrawCullingDetails(const FrameRecord& frame);}

#endif // _PROFILER_MODULES_H_
