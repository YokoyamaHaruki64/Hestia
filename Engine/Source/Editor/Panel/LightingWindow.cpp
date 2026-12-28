/*=============================================================================

 File   : LightingWindow.cpp
 Desc   : .litshの一覧と値の編集パネル

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Editor/Panel/LightingWindow.h"

#include <memory>
#include <string>
#include <utility>

#include "Asset/LightingLibrary.h"
#include "Editor/Command/EditorCommandHistory.h"
#include "Editor/Command/IEditorCommand.h"
#include "Editor/Panel/MaterialPropertyField.h"
#include "imgui_internal.h"

namespace Hestia
{
    namespace
    {
        // 確定した編集 1 回分。適用のたびに保存し、画面とファイルの値を揃える
        class SetLightingPropertiesCmd final : public IEditorCommand
        {
        public:
            SetLightingPropertiesCmd(const LightingShader& shader, PropertyValues before,
                PropertyValues after)
                : m_shader(shader), m_before(std::move(before)), m_after(std::move(after))
            {
            }

            EditorCommandResult Execute() override { return Apply(m_after); }
            EditorCommandResult Undo() override { return Apply(m_before); }
            EditorCommandResult Redo() override { return Apply(m_after); }

        private:
            EditorCommandResult Apply(const PropertyValues& values)
            {
                LightingLibrary::SetValues(m_shader, values);
                LightingLibrary::Save();
                return EditorCommandResult::Applied;
            }

            const LightingShader& m_shader;     // AssetSystem から借用
            PropertyValues m_before;
            PropertyValues m_after;
        };
    }

    void LightingWindow::Draw(EditorCommandHistory& commands, bool editing)
    {
        // 初めて開くときは Material Editor と同じ場所に重ね、ほかのパネルを隠さない
        ImGui::SetNextWindowSize({ 420.0f, 320.0f }, ImGuiCond_FirstUseEver);
        if (const auto* material = ImGui::FindWindowByName("Material Editor"))
            ImGui::SetNextWindowDockID(material->DockId, ImGuiCond_FirstUseEver);
        if (Begin())
        {
            // 編集の途中で別のモデルへ替えると戻す先が分からなくなるので、確定するまで選択を止める
            const auto entries = LightingLibrary::GetEntries();
            ImGui::BeginDisabled(m_before.has_value());
            for (const auto& entry : entries)
            {
                if (ImGui::Selectable(entry.shader->name.c_str(), entry.shader->id == m_selected))
                    m_selected = entry.shader->id;
            }
            ImGui::EndDisabled();
            ImGui::SeparatorText("Properties");

            const auto& entry = entries[m_selected - 1];
            if (entry.shader->layout.GetProperties().empty())
                ImGui::TextDisabled("No properties");
            auto values = entry.values;
            const auto edit = DrawPropertyValues(entry.shader->layout, values,
                editing ? InspectorItemFlags::None : InspectorItemFlags::ReadOnly);
            if (edit.changed)
            {
                // 操作中も画面へすぐ反映する。履歴と保存は確定したときの 1 回だけにする
                if (!m_before)
                    m_before = entry.values;
                LightingLibrary::SetValues(*entry.shader, std::move(values));
            }
            if (m_before && !ImGui::IsAnyItemActive())
                commands.Enqueue(std::make_unique<SetLightingPropertiesCmd>(*entry.shader,
                    *std::exchange(m_before, std::nullopt), entry.values), "Edit Lighting");
        }
        ImGui::End();
    }
}
