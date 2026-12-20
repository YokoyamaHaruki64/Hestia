/*=============================================================================

 File   : EditorSession.cpp
 Desc   : Editor の Edit／Play の遷移と、Scene の退避・復元の手順を定義する。

------------------------------------------------------------------------------

 Date   : 2026/12/20
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Profiler/Profiler.h"
#include "Editor/EditorSession.h"

#include <variant>

#include "Editor/Editor.h"
#include "Log/Logger.h"
#include "Scene/SceneSystem.h"

namespace Hestia
{
    void EditorSession::Initialize(Editor& editor, const EditorEngineOperations& engine, const std::filesystem::path& sdkRoot,
        const std::filesystem::path& gameProjectRoot, const std::filesystem::path& executableDirectory)
    {
        m_editor = &editor;
        m_engine = engine;
        m_build.Initialize(sdkRoot, gameProjectRoot, executableDirectory);
        m_editor->SetCanBuildGame(m_build.CanBuild());
    }

    void EditorSession::Finalize()
    {
        m_build.Finalize();
    }

    bool EditorSession::ShouldUpdate() const
    {
        return m_step.ShouldUpdate(m_editor->GetEditorState());
    }

    bool EditorSession::ProcessRequests(bool runtimeLoaded)
    {
        // ビルド中の要求は残さず、通常の Scene 切り替えも復元が済むまで保留する
        const auto request = m_editor->TakeAction();
        if (m_build.IsBuilding())
        {
            if (const auto built = m_build.Poll())
            {
                m_editor->SetStatus(EditorState::Edit, false);
                if (*built)
                    CompleteBuild(m_buildTarget, runtimeLoaded);
                else
                {
                    m_editor->SetActionMessage("Game build failed. See Build/EditorGameBuild.log.");
                    if (runtimeLoaded)
                        m_editSceneGuid = {};
                }
            }
            return true;
        }
        if (!request)
            return !runtimeLoaded;

        // モードの遷移：Edit から Play は保存とビルドを経て、Play・Pause から Edit は保存した Scene へ戻す
        const auto state = m_editor->GetEditorState();
        if (const auto* target = std::get_if<EditorState>(&*request))
        {
            if (*target == state)
                return false;
            if (state == EditorState::Edit)
                return *target == EditorState::Play && Prepare(EditorState::Play, runtimeLoaded);
            if (*target == EditorState::Edit)
            {
                // Stop は同フレームにゲームが予約した切り替えより先に扱う
                if (Restore(EditorState::Edit))
                {
                    m_editSceneGuid = {};
                    m_editor->SetStatus(EditorState::Edit, false);
                    m_editor->SetActionMessage({});
                }
                else
                    m_editor->SetActionMessage("Stop failed. See Engine log.");
                return true;
            }
            m_editor->SetStatus(*target, false);
            return false;
        }

        // Edit 中の Compile と、Pause 中の 1 フレーム進行
        const auto action = std::get<EditorAction>(*request);
        if (action == EditorAction::Compile && state == EditorState::Edit && m_build.CanBuild())
            return Prepare(EditorState::Edit, runtimeLoaded);
        if (action == EditorAction::Step && state == EditorState::Pause)
            m_step.Request();
        return false;
    }

    bool EditorSession::Prepare(EditorState target, bool runtimeLoaded)
    {
        // DLL の再接続に失敗したあとは、Script の実体がない World で元の保存を上書きしない
        AssetGuid savedGuid = m_editSceneGuid;
        if (runtimeLoaded)
        {
            // Play は File メニューと同じ保存を使い、Compile は Scene だけを書き出す
            if (target == EditorState::Play)
            {
                m_editor->Save();
                if (!m_editor->ProcessSaveRequest())
                    return false;
            }
            else if (!m_editor->SaveScene())
                return false;
            savedGuid = SceneSystem::GetLastSavedSceneGuid();
        }

        // 配布版は保存後に同梱 DLL を読み直し、ビルド成果物の確認を省く
        if (!m_build.CanBuild())
        {
            m_editSceneGuid = savedGuid;
            Reload(target, false);
            return true;
        }

        // 最新の DLL が揃っていれば、Play は MSBuild を起動せずシーンを復元する（Compile は常にビルドする）
        if (target == EditorState::Play && m_build.IsCurrent())
        {
            m_editSceneGuid = savedGuid;
            CompleteBuild(target, runtimeLoaded);
            return true;
        }

        // ビルドの完了は次のフレーム以降に ProcessRequests で確認する
        if (!m_build.Start())
        {
            m_editor->SetActionMessage("Game build could not start. See Engine log.");
            return false;
        }
        m_buildTarget = target;
        m_editSceneGuid = savedGuid;
        m_editor->SetStatus(EditorState::Edit, true);
        m_editor->SetActionMessage({});
        return true;
    }

    void EditorSession::CompleteBuild(EditorState target, bool runtimeLoaded)
    {
        // 比較に失敗した場合は、使用中の DLL をアンロードせずに Edit に留まる
        const auto changed = m_build.HasDllChanges();
        if (!changed)
        {
            Logger::Error("Could not compare Game_raw.dll with Game.dll");
            m_editor->SetActionMessage("Game DLL comparison failed. See Engine log.");
            if (runtimeLoaded)
                m_editSceneGuid = {};
            return;
        }
        Reload(target, *changed);
    }

    void EditorSession::Reload(EditorState target, bool replaceDll)
    {
        // 差分なしでも実体と DLL の static を作り直す。保存した Scene を復元できた時点でモードを確定する
        auto error = m_engine.ReloadGame(m_engine.engine, replaceDll);
        if (error.empty() && !Restore(target))
            error = "Could not restore the saved editor scene";

        // 失敗は Edit に留まって回復する。Script のない World で保存しないよう Runtime を手放す
        if (!error.empty())
        {
            Logger::Error(error);
            m_engine.UnloadGame(m_engine.engine);
            m_editor->SetActionMessage("Game reload failed. See Engine log.");
            return;
        }

        if (target == EditorState::Play)
            Profiler::Reset();
        m_editor->SetStatus(target, false);
        if (target == EditorState::Edit)
            m_editSceneGuid = {};
        m_editor->SetActionMessage(target == EditorState::Edit ? "Compile complete" : "");
    }

    bool EditorSession::Restore(EditorState state)
    {
        // 復元できた World に合わせて、Editor の選択と表示を作り直す
        const bool restored = m_engine.RestoreScene(m_engine.engine, m_editSceneGuid, state == EditorState::Play);
        if (restored)
            m_editor->ResetWorld();
        return restored;
    }
}
