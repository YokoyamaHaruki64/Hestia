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
                    // 現在の GUID を共通の Texture 欄で表示する
                    const auto previous = SceneSystem::GetSettings().m_skyTexture;
                    auto selected = previous;
                    ImGui::TextUnformatted("Sky Texture");
                    ImGui::BeginDisabled(!editing);
                    if (DrawAssetReference(selected, AssetType::Texture, editing, true, &editor) && selected != previous)
                    {
                        // AssetのGUIDで変更前後を記録し、SceneのUndoとRedoに参加させる
                        const auto apply = [](AssetGuid value)
                        {
                            return SceneSystem::SetSkyTexture(value) ?
                                EditorCommandResult::Applied : EditorCommandResult::Rejected;
                        };
                        commands.EnqueueSceneEdit(std::make_unique<LambdaEditorCommand>(
                            [apply, selected] { return apply(selected); },
                            [apply, previous] { return apply(previous); },
                            [apply, selected] { return apply(selected); }), "Set Sky Texture");
                    }
                    ImGui::EndDisabled();
                    ImGui::EndTabItem();
                }
                ImGui::EndTabBar();
            }
        }
        ImGui::End();
    }
}
