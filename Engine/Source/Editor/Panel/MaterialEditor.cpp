/*=============================================================================

 File   : MaterialEditor.cpp
 Desc   : Material の参照と型付き Property を Editor パネルに表示する。

------------------------------------------------------------------------------

 Date   : 2026/12/06
 Author : Yokoyama Haruki

===============================================================================*/

#include "pch.h"
#include "Editor/Panel/MaterialEditor.h"

#include <type_traits>
#include <utility>
#include <variant>

#include "Asset/AssetDB.h"
#include "Asset/AssetSystem.h"
#include "Asset/Material.h"
#include "Asset/MaterialShader.h"
#include "Editor/Command/EditorCommandHistory.h"
#include "Editor/Command/MaterialCommands.h"
#include "Editor/InspectorLayout.h"
#include "Editor/InspectorUI.h"
#include "Editor/Panel/AssetReferenceField.h"
#include "Editor/Panel/MaterialPropertyField.h"
#include "Utility/Include/StringUtils.h"

namespace Hestia
{
    void MaterialEditor::Draw(const AssetDB& database, EditorCommandHistory& commands, bool editing)
    {
        // 対象の更新を先に確定し、この Window の Begin にだけフォーカス要求を渡す
        ImGui::SetNextWindowSize({ 520.0f, 390.0f }, ImGuiCond_FirstUseEver);
        if (const auto request = std::exchange(m_openRequest, std::nullopt))
        {
            const auto* info = database.FindByGuid(*request);
            if (info && info->type == AssetType::Material)
            {
                m_material = *request;
                m_raiseViewportPending = true;
                ImGui::SetNextWindowFocus();
            }
        }

        const bool visible = Begin();
        if (m_raiseViewportPending)
        {
            // Begin 後にドック先の HWND が分かる。新規の Viewport は生成された次の描画で前面に出す
            auto* viewport = ImGui::GetWindowViewport();
            if (viewport->PlatformWindowCreated && viewport->PlatformUserData)
            {
                if (const auto focus = ImGui::GetPlatformIO().Platform_SetWindowFocus)
                    focus(viewport);
                m_raiseViewportPending = false;
            }
        }
        if (visible)
        {
            // AssetDB から削除された対象は、キャッシュに残っていても編集しない
            if (m_material && !database.FindByGuid(m_material))
                m_material = {};
            ImGui::TextUnformatted("Material");
            ImGui::PushID("Target Material");
            DrawAssetReference(m_material, AssetType::Material, true, false);
            ImGui::PopID();
            ImGui::Separator();

            if (const auto* info = database.FindByGuid(m_material))
            {
                const auto name = PathToUtf8(PathFromUtf8(info->path).stem());
                ImGui::Text("Name: %s", name.c_str());
                if (const auto* material = AssetSystem::Get(AssetSystem::Load<Material>(m_material)))
                    DrawProperties(*material, commands, editing && !info->builtin);
            }
        }
        ImGui::End();
    }

    void MaterialEditor::DrawProperties(const Material& material, EditorCommandHistory& commands, bool editable)
    {
        // Shader の差し替えが確定した次のフレームから、新しい宣言順で表示する
        const auto* shader = material.GetShader();
        auto shaderGuid = shader ? AssetSystem::GetReference(shader->GetHandle()) : AssetGuid{};
        ImGui::TextUnformatted("Shader");
        ImGui::PushID("Shader");
        if (DrawAssetReference(shaderGuid, AssetType::MaterialShader, editable, false))
            commands.EnqueueMaterialEdit(std::make_unique<SetMaterialShaderCmd>(m_material, shaderGuid));
        ImGui::PopID();
        if (!shader)
            return;

        ImGui::SeparatorText("Properties");
        const auto flags = editable ? InspectorItemFlags::None : InspectorItemFlags::ReadOnly;
        for (const auto& property : shader->GetProperties())
        {
            const auto id = Material::MakePropertyID(property.name);
            auto value = *material.FindPropertyValue(id);
            ImGui::PushID(property.name.c_str());
            const auto& label = property.displayName.empty() ? property.name : property.displayName;
            const auto edit = DrawMaterialProperty(label.c_str(), property, value, flags);

            // 同じ Property の操作が続く間は同じ番号を使い、ドラッグ中の変更を 1 件の履歴にまとめる
            if (edit.active && (m_dragId == 0 || m_dragProperty != id))
            {
                m_dragProperty = id;
                m_dragId = IInspectorItem::NextDragId();
            }
            else if (!edit.active && m_dragProperty == id)
                m_dragId = 0;
            if (edit.changed)
                commands.EnqueueMaterialEdit(std::make_unique<SetMaterialPropertyCmd>(m_material, id, std::move(value)),
                    edit.active ? m_dragId : 0);
            ImGui::PopID();
        }
    }
}
