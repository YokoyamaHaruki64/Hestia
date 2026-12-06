/*=============================================================================

 File   : MaterialEditor.cpp
 Desc   : Material の参照と型付き Property を Editor パネルに表示する。

------------------------------------------------------------------------------

 Date   : 2026/12/06
 Author : Yokoyama Haruki

===============================================================================*/

#include "pch.h"
#include "Editor/Panel/MaterialEditor.h"

#include <utility>

#include "Asset/AssetDB.h"
#include "Asset/AssetSystem.h"
#include "Asset/Material.h"
#include "Asset/MaterialShader.h"
#include "Editor/Command/EditorCommandHistory.h"
#include "Editor/Command/MaterialCommands.h"
#include "Editor/Panel/AssetReferenceField.h"
#include "Utility/Include/StringUtils.h"

namespace Hestia
{
    namespace
    {
        struct DrawMaterialProperty
        {
            const MaterialPropertyDesc& m_property;
            std::size_t& m_serial;
            std::size_t m_drag = 0;
            bool m_editable;

            bool TrackDrag(bool changed)
            {
                if (ImGui::IsItemActivated())
                    ++m_serial;
                if (changed)
                    m_drag = m_serial;
                return changed;
            }

            bool operator()(bool& value) { return ImGui::Checkbox("##Value", &value); }
            bool operator()(int32_t& value) { return TrackDrag(ImGui::DragInt("##Value", &value)); }
            bool operator()(float& value)
            {
                if (m_property.m_range)
                {
                    const auto [minimum, maximum] = *m_property.m_range;
                    if (minimum == maximum)
                    {
                        ImGui::Text("%.3f", value);
                        return false;
                    }
                    return TrackDrag(ImGui::SliderFloat("##Value", &value, minimum, maximum, "%.3f",
                        ImGuiSliderFlags_AlwaysClamp));
                }
                return TrackDrag(ImGui::DragFloat("##Value", &value, 0.01f));
            }
            bool operator()(Vector2& value) { return TrackDrag(ImGui::DragFloat2("##Value", &value.x, 0.01f)); }
            bool operator()(Vector3& value) { return TrackDrag(ImGui::DragFloat3("##Value", &value.x, 0.01f)); }
            bool operator()(Vector4& value) { return TrackDrag(ImGui::DragFloat4("##Value", &value.x, 0.01f)); }
            bool operator()(Color& value) { return TrackDrag(ImGui::ColorEdit4("##Value", &value.r)); }

            bool operator()(Matrix3x3& value) { return DrawRows(value.m); }
            bool operator()(Matrix4x4& value) { return DrawRows(value.m); }

            template<std::size_t Size>
            bool DrawRows(float (&rows)[Size][Size])
            {
                // 行ごとに ID を分け、変更した行のドラッグをコマンドへ渡す
                bool changed = false;
                for (std::size_t row = 0; row < Size; ++row)
                {
                    ImGui::PushID(static_cast<int>(row));
                    ImGui::SetNextItemWidth(-1.0f);
                    changed |= TrackDrag(ImGui::DragScalarN("##Row", ImGuiDataType_Float, rows[row],
                        static_cast<int>(Size), 0.01f));
                    ImGui::PopID();
                }
                return changed;
            }

            bool operator()(AssetHandle<Texture>& value)
            {
                auto guid = AssetSystem::GetReference(value);
                if (!DrawAssetReference(guid, AssetType::Texture, m_editable, true))
                    return false;
                const auto texture = guid ? AssetSystem::Load<Texture>(guid) : AssetHandle<Texture>{};
                if (guid && !texture.IsValid())
                    return false;
                value = texture;
                return true;
            }
        };
    }

    void MaterialEditor::Draw(const AssetDB& database, EditorCommandHistory& commands, bool editing)
    {
        // 対象の更新を先に確定し、この Window の Begin にだけフォーカス要求を渡す
        ImGui::SetNextWindowSize({ 520.0f, 390.0f }, ImGuiCond_FirstUseEver);
        if (const auto request = std::exchange(m_openRequest, std::nullopt))
        {
            const auto* info = database.FindByGuid(*request);
            if (info && info->m_type == AssetType::Material)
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
                const auto name = PathToUtf8(PathFromUtf8(info->m_path).stem());
                ImGui::Text("Name: %s", name.c_str());
                if (const auto* material = AssetSystem::Get(AssetSystem::Load<Material>(m_material)))
                    DrawProperties(*material, commands, editing && !info->m_builtin);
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
        if (!ImGui::BeginTable("Properties", 2, ImGuiTableFlags_SizingStretchProp))
            return;
        ImGui::TableSetupColumn("Property", ImGuiTableColumnFlags_WidthStretch, 0.35f);
        ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch, 0.65f);
        for (const auto& property : shader->GetProperties())
        {
            const auto id = Material::MakePropertyID(property.m_name);
            auto value = *material.FindPropertyValue(id);
            ImGui::PushID(property.m_name.c_str());
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(property.m_displayName.empty() ? property.m_name.c_str() : property.m_displayName.c_str());
            ImGui::TableSetColumnIndex(1);
            ImGui::SetNextItemWidth(-1.0f);

            // 参照パスのツールチップは閲覧時も使い、他の入力欄は編集状態に従う
            ImGui::BeginDisabled(!editable && !std::holds_alternative<AssetHandle<Texture>>(value));
            DrawMaterialProperty draw{ property, m_dragSerial, 0, editable };
            if (std::visit(draw, value))
                commands.EnqueueMaterialEdit(std::make_unique<SetMaterialPropertyCmd>(m_material, id, std::move(value)),
                    draw.m_drag);
            ImGui::EndDisabled();
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
}
