/*=============================================================================

 File   : ViewStatsOverlay.cpp
 Desc   : Profilerの最新集計をSceneとGameの画像へ表示する

------------------------------------------------------------------------------

 Date   : 2026/12/18
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Editor/Profiler/ViewStatsOverlay.h"

#include <algorithm>
#include <format>

#include "imgui.h"
#include "Profiler/Profiler.h"

namespace Hestia
{
    void ViewStatsOverlay::DrawToolbar()
    {
        if (!ImGui::BeginMenuBar())
            return;

        if (ImGui::MenuItem("Stats", nullptr, &m_enabled))
            m_nextRefresh = 0.0;
        ImGui::EndMenuBar();
    }

    void ViewStatsOverlay::Draw(const RenderTarget* target, const ImVec2& imageMin, const ImVec2& imageMax)
    {
        if (!m_enabled)
            return;

        // 表示更新時だけ最新フレームを読み、文字列を組み立てる
        const auto now = ImGui::GetTime();
        if (now >= m_nextRefresh)
        {
            m_nextRefresh = now + 0.225;
            RefreshText(target);
        }

        // 画像の端に収め、ImGuiの入力領域は追加しない
        constexpr float margin = 6.0f;
        constexpr float padding = 8.0f;
        const auto textSize = ImGui::CalcTextSize(m_text.c_str());
        const ImVec2 min{ std::max(imageMin.x + margin, imageMax.x - margin - textSize.x - padding * 2.0f),
            imageMin.y + margin };
        const ImVec2 max{ min.x + textSize.x + padding * 2.0f, min.y + textSize.y + padding * 2.0f };
        auto* drawList = ImGui::GetWindowDrawList();
        drawList->PushClipRect(imageMin, imageMax, true);
        drawList->AddRectFilled(min, max, IM_COL32(16, 20, 27, 210), 4.0f);
        drawList->AddText({ min.x + padding, min.y + padding }, IM_COL32(238, 242, 249, 255), m_text.c_str());
        drawList->PopClipRect();
    }

    void ViewStatsOverlay::RefreshText(const RenderTarget* target)
    {
        const auto stats = Profiler::ReadLiveStats(reinterpret_cast<std::uintptr_t>(target));
        if (!stats)
        {
            m_text = "Collecting frame stats...";
            return;
        }

        // CPUと直近ReadbackのGPU時間から、処理時間で見たFPS上限を算出する
        if (stats->frameTimeMs > 0.0f)
            m_text = std::format("{:.1f} FPS  |  Frame {:.2f} ms", 1000.0f / stats->frameTimeMs, stats->frameTimeMs);
        else
            m_text = "FPS --  |  Frame -- ms";
        m_text += std::format("\nMain {:.2f} ms  |  Render {:.2f} ms  |  GPU ",
            stats->mainWorkMs, stats->renderWorkMs);
        m_text += stats->gpuWorkMs ? std::format("{:.2f} ms", *stats->gpuWorkMs) : "-- ms";
        const auto workMs = std::max({ stats->mainWorkMs, stats->renderWorkMs, stats->gpuWorkMs.value_or(0.0f) });
        m_text += workMs > 0.0f ? std::format("\nEstimated FPS {:.1f}", 1000.0f / workMs) : "\nEstimated FPS --";

        if (const auto& memory = stats->memory)
        {
            constexpr double bytesPerMb = 1024.0 * 1024.0;
            m_text += std::format("\nRAM {:.1f} MB", memory->ramWorkingSetBytes / bytesPerMb);
            m_text += memory->vramBudgetBytes != 0
                ? std::format("  |  VRAM {:.1f} / {:.1f} MB", memory->vramUsageBytes / bytesPerMb,
                    memory->vramBudgetBytes / bytesPerMb)
                : "  |  VRAM --";
        }
        else
            m_text += "\nRAM --  |  VRAM --";

        // Cameraが同じターゲットに複数提出された場合は、そのターゲットの集計を表示する
        if (!stats->hasView)
        {
            m_text += "\nView stats unavailable";
            return;
        }

        const auto& render = stats->render;
        const auto& culling = stats->culling;
        const auto visible = culling.staticVisible + culling.dynamicVisible;
        const auto candidates = culling.staticCandidates + culling.dynamicCandidates;
        m_text += std::format("\nDraw Calls {}  |  Batches {}  |  Instances {}\nTriangles {}  |  Vertices {}"
            "\nVisible {}  |  Culled {}  |  Shadow Draw Calls {}",
            render.drawCalls, render.batches, render.instances, render.triangles,
            render.vertices, visible, candidates - std::min(visible, candidates), stats->shadowDrawCalls);
    }
}
