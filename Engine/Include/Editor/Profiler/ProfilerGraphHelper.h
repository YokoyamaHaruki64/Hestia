/*=============================================================================

 File   : ProfilerGraphHelper.h
 Desc   : ImDrawListによる履歴グラフと共有ナビゲーション

------------------------------------------------------------------------------

 Date   : 2026/12/17
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _PROFILER_GRAPH_HELPER_H_
#define _PROFILER_GRAPH_HELPER_H_

#include <span>

#include "imgui.h"
#include "Editor/Profiler/ProfilerViewState.h"
#include "Profiler/Profiler.h"

namespace Hestia
{
    enum class ProfilerGraphStyle
    {
        Overview,
        StackedBars,
        IndependentLines,
        CullingLines, // Static・DynamicそれぞれのCandidatesとVisibleを同じ軸で表示
    };

    struct ProfilerSeries
    {
        const char* m_label;
        ImU32 m_color;
        double (*m_read)(const FrameRecord&);
    };

    /// @brief 表示領域の分割と履歴のダウンサンプリング結果を別々に保持する
    class ProfilerGraphHelper
    {
    public:
        /// @brief グラフを描画して共有範囲を操作する
        /// @return グラフ上のクリックでフレームを選択した場合はtrue
        bool Draw(const char* id, float height, ProfilerGraphStyle style,
            std::span<const ProfilerSeries> series, std::uint32_t visibleMask,
            const Profiler::ReadHistory& history, ProfilerViewState& view);

    private:
        static constexpr std::size_t MAX_SERIES = 8;

        struct Extremes
        {
            float m_first = 0.0f;
            float m_last = 0.0f;
            float m_min = 0.0f;
            float m_max = 0.0f;
            bool m_hasValue = false;
        };

        struct Bucket
        {
            std::uint64_t m_firstFrameId = 0;
            std::uint64_t m_lastFrameId = 0;
            std::uint64_t m_peakFrameId = 0;
            float m_peakTotal = 0.0f;
            std::array<float, MAX_SERIES> m_peakValues{};
            std::array<Extremes, MAX_SERIES> m_extremes{};
        };

        void UpdateCache(int pixels, ProfilerGraphStyle style, std::span<const ProfilerSeries> series,
            std::uint32_t visibleMask, const Profiler::ReadHistory& history, const ProfilerViewState& view);
        void DrawSeries(ImDrawList& draw, ImVec2 origin, ImVec2 size, ProfilerGraphStyle style,
            std::span<const ProfilerSeries> series, std::uint32_t visibleMask) const;

        std::vector<Bucket> m_buckets;
        std::array<float, MAX_SERIES> m_upperLimits{};
        std::uint64_t m_first = 0;
        std::uint64_t m_last = 0;
        std::uint64_t m_revision = 0;
        int m_pixels = 0;
        std::uint32_t m_visibleMask = 0;
        ProfilerGraphStyle m_style = ProfilerGraphStyle::Overview;
        bool m_dragging = false;
        float m_dragRemainder = 0.0f;
    };
}

#endif // _PROFILER_GRAPH_HELPER_H_
