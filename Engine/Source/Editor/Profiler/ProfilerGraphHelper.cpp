/*=============================================================================

 File   : ProfilerGraphHelper.cpp
 Desc   : 画素幅に応じたピーク・極値保持と履歴グラフ描画

------------------------------------------------------------------------------

 Date   : 2026/12/17
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Editor/Profiler/ProfilerGraphHelper.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

namespace Hestia
{
    namespace
    {
        void DrawFrameBudgetGuides(ImDrawList& draw, ImVec2 origin, ImVec2 size, float upperLimitMs)
        {
            // ラベルが重なる場合は60・120・30 FPSを優先する
            constexpr std::array fpsThresholds{ 60, 120, 30, 5000, 2000, 1000, 500, 240, 5 };
            struct GuideBounds
            {
                float m_top;
                float m_bottom;
            };
            std::array<GuideBounds, fpsThresholds.size()> drawnGuides{};
            std::size_t drawnCount = 0;
            const ImVec2 end{ origin.x + size.x, origin.y + size.y };
            const float textHeight = ImGui::GetTextLineHeight();
            constexpr float minGap = 4.0f;

            // 軸の下端10%を空け、表示スケールに対して小さすぎる予算線を省く
            const float lowerGuideMs = upperLimitMs * 0.1f;
            for (const auto fps : fpsThresholds)
            {
                const float budgetMs = 1000.0f / static_cast<float>(fps);
                if (budgetMs < lowerGuideMs || budgetMs > upperLimitMs)
                    continue;

                // 線はフレーム予算の実値に置き、線とラベルの両方が収まる高さで間引く
                const float y = end.y - budgetMs / upperLimitMs * size.y;
                const float labelY = std::max(origin.y + 1.0f, y - textHeight - 2.0f);
                const GuideBounds bounds{ std::min(y, labelY - 1.0f), std::max(y, labelY + textHeight + 1.0f) };
                if (std::ranges::any_of(std::span(drawnGuides).first(drawnCount), [&](const GuideBounds& previous)
                {
                    return bounds.m_top < previous.m_bottom + minGap && bounds.m_bottom + minGap > previous.m_top;
                }))
                    continue;

                drawnGuides[drawnCount++] = bounds;
                const auto lineColor = fps == 60 ? IM_COL32(221, 229, 240, 160) : IM_COL32(221, 229, 240, 105);
                draw.AddLine({ origin.x, y }, { end.x, y }, lineColor);

                // 棒や折れ線が透ける半透明の背景を敷き、予算は小数第2位まで表示する
                char label[32];
                std::snprintf(label, sizeof(label), "%.2fms(%dFPS)", budgetMs, fps);
                const float textWidth = ImGui::CalcTextSize(label).x;
                if (textWidth + 8.0f <= size.x)
                {
                    const float labelX = origin.x + 5.0f;
                    draw.AddRectFilled({ labelX - 2.0f, labelY - 1.0f },
                        { labelX + textWidth + 2.0f, labelY + textHeight + 1.0f },
                        ImGui::GetColorU32(IM_COL32(16, 20, 27, 166)));
                    draw.AddText({ labelX, labelY }, ImGui::GetColorU32(ImGuiCol_Text), label);
                }
            }
        }
    }

    void ProfilerGraphHelper::UpdateCache(int pixels, ProfilerGraphStyle style, std::span<const ProfilerSeries> series,
        std::uint32_t visibleMask, const Profiler::ReadHistory& history, const ProfilerViewState& view)
    {
        // 範囲とピクセル幅が一致すればバケット境界を再利用する
        const bool layoutChanged = m_first != view.m_viewStart || m_last != view.m_viewEnd || m_pixels != pixels;
        if (!layoutChanged && m_revision == history.GetRevision() && m_visibleMask == visibleMask && m_style == style)
            return;

        if (layoutChanged)
        {
            m_first = view.m_viewStart;
            m_last = view.m_viewEnd;
            m_pixels = pixels;
            const auto count = view.GetHistorySpan();
            const auto columns = std::min<std::uint64_t>(count, pixels);
            m_buckets.resize(static_cast<std::size_t>(columns));
            for (std::uint64_t i = 0; i < columns; ++i)
            {
                m_buckets[i].m_firstFrameId = m_first + i * count / columns;
                m_buckets[i].m_lastFrameId = m_first + (i + 1) * count / columns - 1;
            }
        }

        // 棒は合計の最大フレーム、線は各系列の最初・最後と両極値を保持する
        m_revision = history.GetRevision();
        m_visibleMask = visibleMask;
        m_style = style;
        m_upperLimits.fill(0.0f);
        const bool culling = style == ProfilerGraphStyle::CullingLines;
        float stackedMax = 0.0f;
        for (auto& bucket : m_buckets)
        {
            bucket.m_peakFrameId = 0;
            bucket.m_peakTotal = 0.0f;
            bucket.m_extremes.fill({});
            bool hasSamples = false;
            for (auto id = bucket.m_firstFrameId; id <= bucket.m_lastFrameId; ++id)
            {
                const auto* frame = history.Find(id);
                if (!frame)
                    continue;

                std::array<float, MAX_SERIES> values{};
                float total = 0.0f;
                for (std::size_t i = 0; i < series.size(); ++i)
                {
                    const bool visible = (visibleMask & (1u << i)) != 0;
                    if (!visible && !culling)
                        continue;

                    const float value = static_cast<float>(series[i].m_read(*frame));
                    if (!std::isfinite(value))
                        continue;

                    // Cullingの共通スケールは片方を隠しても維持する
                    if (style != ProfilerGraphStyle::StackedBars)
                        m_upperLimits[i] = std::max(m_upperLimits[i], value);
                    if (!visible)
                        continue;

                    values[i] = value;
                    total += value;
                    if (style == ProfilerGraphStyle::StackedBars)
                        continue;

                    auto& range = bucket.m_extremes[i];
                    if (!range.m_hasValue)
                        range = { value, value, value, value, true };
                    range.m_last = value;
                    range.m_min = std::min(range.m_min, value);
                    range.m_max = std::max(range.m_max, value);
                }
                if (!hasSamples || total > bucket.m_peakTotal)
                {
                    bucket.m_peakTotal = total;
                    bucket.m_peakFrameId = id;
                    bucket.m_peakValues = values;
                }
                hasSamples = true;
            }
            stackedMax = std::max(stackedMax, bucket.m_peakTotal);
        }

        // Y軸は表示中の計測値から決め、予算線のために上限を広げない
        constexpr float headroom = 1.1f;
        if (style == ProfilerGraphStyle::Overview)
        {
            const float maximum = *std::max_element(m_upperLimits.begin(), m_upperLimits.end());
            m_upperLimits.fill(maximum > 0.0f ? maximum * headroom : 1.0f);
            return;
        }

        // Breakdownの上端には余白を取り、全フレームがゼロの場合も有効な範囲を保つ
        if (style == ProfilerGraphStyle::StackedBars)
        {
            m_upperLimits.fill(stackedMax > 0.0f ? stackedMax * headroom : 1.0f);
            return;
        }
        if (culling)
        {
            // Cullingの系列順はStaticの組、Dynamicの組
            m_upperLimits[0] = m_upperLimits[1] = std::max(m_upperLimits[0], m_upperLimits[1]);
            m_upperLimits[2] = m_upperLimits[3] = std::max(m_upperLimits[2], m_upperLimits[3]);
        }
        for (auto& limit : m_upperLimits)
            limit = limit > 0.0f ? limit * headroom : 1.0f;
    }

    void ProfilerGraphHelper::DrawSeries(ImDrawList& draw, ImVec2 origin, ImVec2 size, ProfilerGraphStyle style,
        std::span<const ProfilerSeries> series, std::uint32_t visibleMask) const
    {
        const ImVec2 end{ origin.x + size.x, origin.y + size.y };
        const float frameWidth = size.x / static_cast<float>(m_last - m_first + 1);
        const auto toX = [&](std::uint64_t id) { return origin.x + static_cast<float>(id - m_first) * frameWidth; };
        const auto toY = [&](float value, std::size_t i) { return end.y - value / m_upperLimits[i] * size.y; };

        if (style == ProfilerGraphStyle::StackedBars)
        {
            for (const auto& bucket : m_buckets)
            {
                if (bucket.m_peakFrameId == 0)
                    continue;

                float sum = 0.0f;
                const float left = toX(bucket.m_firstFrameId);
                const float right = toX(bucket.m_lastFrameId + 1);
                for (std::size_t j = 0; j < series.size(); ++j)
                {
                    const float value = bucket.m_peakValues[j];
                    if (value == 0.0f)
                        continue;
                    const float bottom = toY(sum, j);
                    sum += value;
                    draw.AddRectFilled({ left, toY(sum, j) }, { right, bottom }, series[j].m_color);
                }
            }
            return;
        }

        for (std::size_t i = 0; i < series.size(); ++i)
        {
            if ((visibleMask & (1u << i)) == 0)
                continue;

            ImVec2 previous{};
            bool connected = false;
            for (const auto& bucket : m_buckets)
            {
                const auto& range = bucket.m_extremes[i];
                if (!range.m_hasValue)
                {
                    connected = false;
                    continue;
                }

                const float x = 0.5f * (toX(bucket.m_firstFrameId) + toX(bucket.m_lastFrameId + 1));
                const ImVec2 first{ x, toY(range.m_first, i) };
                if (connected)
                    draw.AddLine(previous, first, series[i].m_color, 1.4f);

                const float low = toY(range.m_min, i);
                const float high = toY(range.m_max, i);
                if (low != high)
                    draw.AddLine({ x, low }, { x, high }, series[i].m_color, 1.4f);
                else if (!connected)
                    draw.AddCircleFilled(first, 1.6f, series[i].m_color);
                previous = { x, toY(range.m_last, i) };
                connected = true;
            }
        }
    }

    bool ProfilerGraphHelper::Draw(const char* id, float height, ProfilerGraphStyle style,
        std::span<const ProfilerSeries> series, std::uint32_t visibleMask,
        const Profiler::ReadHistory& history, ProfilerViewState& view)
    {
        const ImVec2 size{ std::max(1.0f, ImGui::GetContentRegionAvail().x), height };
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        if (!ImGui::IsRectVisible(origin, { origin.x + size.x, origin.y + size.y }))
        {
            ImGui::Dummy(size);
            return false;
        }

        const bool clicked = ImGui::InvisibleButton(id, size);
        const bool hovered = ImGui::IsItemHovered();
        const auto& io = ImGui::GetIO();
        const float fraction = std::clamp((io.MousePos.x - origin.x) / size.x, 0.0f, 1.0f);
        const auto oldest = history.GetOldestFrameId();
        const auto newest = history.GetNewestFrameId();

        // Ctrl+ホイールでカーソル下を拡大縮小し、通常のホイールは縦スクロールへ渡す
        if (ImGui::IsItemActivated())
        {
            m_dragging = false;
            m_dragRemainder = 0.0f;
        }
        if (hovered && io.KeyCtrl && ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY) && io.MouseWheel != 0.0f)
        {
            const auto count = view.GetCount();
            const auto total = newest - oldest + 1;
            const auto nextCount = static_cast<std::uint64_t>(std::lround(std::clamp(
                static_cast<float>(count) * std::pow(1.25f, -io.MouseWheel),
                static_cast<float>(std::min<std::uint64_t>(8, total)), static_cast<float>(HISTORY_SIZE))));
            if (nextCount != count)
            {
                // 履歴の左に空白があるときも、空白込みの横軸でカーソル位置を保つ
                const auto blankOffset = static_cast<std::int64_t>(nextCount - std::min(nextCount, total))
                    - static_cast<std::int64_t>(count - view.GetHistorySpan());
                const auto shift = std::lround(fraction * (static_cast<float>(count) - static_cast<float>(nextCount)));
                view.SetRange(static_cast<std::int64_t>(view.m_viewStart) + shift + blankOffset, nextCount, oldest, newest);
                view.m_followLive = false;
            }
        }
        // ドラッグはフレーム単位で履歴を横へ送る
        if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
        {
            m_dragging = true;
            m_dragRemainder -= io.MouseDelta.x / size.x * static_cast<float>(view.GetCount());
            const auto shift = static_cast<std::int64_t>(m_dragRemainder);
            m_dragRemainder -= static_cast<float>(shift);
            view.SetRange(static_cast<std::int64_t>(view.m_viewStart) + shift, view.GetCount(), oldest, newest);
            view.m_followLive = false;
        }

        // 右寄せした履歴のピクセル幅に合わせて集約し、左の空白にはフレームを割り当てない
        const auto count = view.GetCount();
        const auto historySpan = view.GetHistorySpan();
        const auto blankCount = count - historySpan;
        const float frameWidth = size.x / static_cast<float>(count);
        const float historyWidth = frameWidth * static_cast<float>(historySpan);
        const ImVec2 historyOrigin{ origin.x + frameWidth * static_cast<float>(blankCount), origin.y };
        UpdateCache(std::max(1, static_cast<int>(historyWidth)), style, series, visibleMask, history, view);
        const auto offset = std::min(static_cast<std::uint64_t>(fraction * count), count - 1);
        std::uint64_t hoverFrame = 0;
        if (offset >= blankCount)
        {
            const auto cursorFrame = m_first + (offset - blankCount);
            const auto bucket = std::lower_bound(m_buckets.begin(), m_buckets.end(), cursorFrame,
                [](const Bucket& item, std::uint64_t frameId) { return item.m_lastFrameId < frameId; });
            hoverFrame = style != ProfilerGraphStyle::StackedBars && history.Find(cursorFrame)
                ? cursorFrame : bucket->m_peakFrameId;
        }
        if (hovered)
            view.m_nextHoveredFrameId = hoverFrame;

        const bool selected = clicked && !m_dragging && hoverFrame != 0;
        if (selected)
        {
            view.m_selectedFrameId = hoverFrame;
            view.m_followLive = false;
        }

        // バケット代表と選択フレームを全グラフで同じ横方向の範囲に対応付ける
        auto& draw = *ImGui::GetWindowDrawList();
        const ImVec2 end{ origin.x + size.x, origin.y + size.y };
        draw.AddRectFilled(origin, end, ImGui::GetColorU32(ImGuiCol_FrameBg));
        draw.PushClipRect(origin, end, true);
        DrawSeries(draw, historyOrigin, { historyWidth, size.y }, style, series, visibleMask);
        const auto highlight = [&](std::uint64_t frameId, ImU32 color)
        {
            if (frameId < m_first || frameId > m_last)
                return;
            const float x = historyOrigin.x + static_cast<float>(frameId - m_first) * frameWidth;
            draw.AddRectFilled({ x, origin.y }, { x + std::max(1.0f, frameWidth), end.y }, color);
        };
        highlight(hovered ? hoverFrame : view.m_hoveredFrameId, IM_COL32(255, 255, 255, 42));
        highlight(view.m_selectedFrameId, IM_COL32(255, 255, 255, 88));
        if (style == ProfilerGraphStyle::Overview || style == ProfilerGraphStyle::StackedBars)
            DrawFrameBudgetGuides(draw, origin, size, m_upperLimits[0]);
        draw.PopClipRect();

        if (hovered && offset >= blankCount && !m_dragging && ImGui::BeginItemTooltip())
        {
            if (const auto* frame = history.Find(hoverFrame))
            {
                ImGui::Text("Frame %llu", static_cast<unsigned long long>(frame->m_frameId));
                for (std::size_t i = 0; i < series.size(); ++i)
                {
                    if ((visibleMask & (1u << i)) == 0)
                        continue;
                    const double value = series[i].m_read(*frame);
                    if (std::isfinite(value))
                        ImGui::Text("%s   %.2f", series[i].m_label, value);
                    else
                        ImGui::Text("%s   —", series[i].m_label);
                }
            }
            else
                ImGui::TextUnformatted("No completed frame");
            ImGui::EndTooltip();
        }
        if (ImGui::IsItemDeactivated())
            m_dragging = false;
        return selected;
    }
}
