/*=============================================================================

 File   : InspectorLayout.cpp
 Desc   : Inspector の項目を宣言順に描画する

------------------------------------------------------------------------------

 Date   : 2026/12/10
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Editor/InspectorLayout.h"

#include "ECS/ECSSystem.h"

namespace Hestia
{
    std::size_t IInspectorItem::NextDragId() noexcept
    {
        static std::size_t nextDragId = 0;
        return ++nextDragId;
    }

    void InspectorLayout::DrawUI(EntityHandle entity, EditorCommandHistory& commands)
    {
        if (ECSSystem::GetLiveEntitySlot(entity) == nullptr)
            return;

        // Layout と Entity をスコープに入れ、タイトルが同じ項目も宣言順で区別する
        ImGui::PushID(this);
        ImGui::PushID(static_cast<int>(entity.m_index));
        ImGui::PushID(static_cast<int>(entity.m_generation));
        for (std::size_t index = 0; index < m_items.size(); ++index)
        {
            ImGui::PushID(static_cast<int>(index));
            m_items[index]->DrawUI(entity, commands);
            ImGui::PopID();
        }
        ImGui::PopID();
        ImGui::PopID();
        ImGui::PopID();
    }
}
