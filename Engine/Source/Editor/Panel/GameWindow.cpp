/*=============================================================================

 File   : GameWindow.cpp
 Desc   : SceneColor を表示して次に使う 16:9 の描画サイズを保持する

------------------------------------------------------------------------------

 Date   : 2026/12/06
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Editor/Panel/GameWindow.h"

#include <algorithm>
#include <cmath>

namespace Hestia
{
    void GameWindow::Draw(std::uint64_t textureId, const RenderTarget* target)
    {
        m_viewportId = 0;
        if (Begin(ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_MenuBar))
        {
            m_stats.DrawToolbar();

            // Win32 の内容領域から 16:9 の整数ピクセル寸法を求める
            const auto available = ImGui::GetContentRegionAvail();
            const float units = std::floor(std::min(available.x / 16.0f, available.y / 9.0f));
            if (units >= 1.0f)
            {
                m_screenSize = { units * 16.0f, units * 9.0f };
                m_viewportId = ImGui::GetWindowViewport()->ID;

                // 表示を再開したフレームは、次フレームの Scene 描画に向けてサイズだけ反映する
                if (textureId)
                {
                    const auto cursor = ImGui::GetCursorPos();
                    ImGui::SetCursorPos({ cursor.x + (available.x - m_screenSize.x) * 0.5f,
                        cursor.y + (available.y - m_screenSize.y) * 0.5f });
                    ImGui::Image(static_cast<ImTextureID>(textureId), { m_screenSize.x, m_screenSize.y });
                    m_stats.Draw(target, ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
                }
            }
        }
        ImGui::End();
    }
}
