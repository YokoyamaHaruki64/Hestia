/*=============================================================================

 File   : SettingsWindow.cpp
 Desc   : Scene 固有の設定を表示して編集する

------------------------------------------------------------------------------

 Date   : 2026/12/07
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Editor/Panel/SettingsWindow.h"

#include "Editor/Command/EditorCommandHistory.h"
#include "Editor/Command/LambdaEditorCommand.h"
#include "Editor/Editor.h"
#include "Editor/Panel/AssetReferenceField.h"
#include "Scene/SceneSystem.h"

namespace Hestia
{
    void SettingsWindow::Draw(Editor& editor, EditorCommandHistory& commands, bool editing)
    {
        if (!m_open)
            return;

        const auto* viewport = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos({ viewport->WorkPos.x + 24.0f, viewport->WorkPos.y + 24.0f }, ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize({ 340.0f, 280.0f }, ImGuiCond_FirstUseEver);
        if (Begin(0, &m_open))
        {
            // 後から設定単位を増やせるよう、Scene 設定は Tab 内に置く
            if (ImGui::BeginTabBar("##SettingsTabs"))
            {
                if (ImGui::BeginTabItem("Scene Settings"))
                {
                    // Asset参照欄ごとにImGuiのIDを分け、GUIDの変更をScene編集履歴に記録する
                    const auto drawSetting = [&](const char* label, AssetType type, AssetGuid SceneSettings::*field,
                        bool (*setValue)(AssetGuid), const char* commandName)
                    {
                        const auto previous = SceneSystem::GetSettings().*field;
                        auto selected = previous;
                        ImGui::PushID(label);
                        ImGui::TextUnformatted(label);
                        const bool changed = DrawAssetReference(selected, type, editing, true, &editor);
                        ImGui::PopID();
                        if (!changed || selected == previous)
                            return;

                        // Materialを解除して既定値に戻った結果が同じなら変更履歴を増やさない
                        const auto apply = [field, setValue](AssetGuid value)
                        {
                            const auto before = SceneSystem::GetSettings().*field;
                            if (!setValue(value))
                                return EditorCommandResult::Rejected;
                            return SceneSystem::GetSettings().*field != before ?
                                EditorCommandResult::Applied : EditorCommandResult::NoChange;
                        };
                        commands.EnqueueSceneEdit(std::make_unique<LambdaEditorCommand>(
                            [apply, selected] { return apply(selected); },
                            [apply, previous] { return apply(previous); },
                            [apply, selected] { return apply(selected); }), commandName);
                    };
                    ImGui::BeginDisabled(!editing);
                    drawSetting("Sky Material", AssetType::Material, &SceneSettings::m_skyMaterial,
                        SceneSystem::SetSkyMaterial, "Set Sky Material");
                    drawSetting("Sky Texture", AssetType::Texture, &SceneSettings::m_skyTexture,
                        SceneSystem::SetSkyTexture, "Set Sky Texture");
                    ImGui::EndDisabled();
                    ImGui::EndTabItem();
                }
                ImGui::EndTabBar();
            }
        }
        ImGui::End();
    }
}
