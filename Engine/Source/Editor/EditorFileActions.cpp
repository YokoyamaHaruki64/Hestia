/*=============================================================================

 File   : EditorFileActions.cpp
 Desc   : Editor の保存・Scene を開く操作・File メニュー・未保存の確認を定義する。

------------------------------------------------------------------------------

 Date   : 2026/12/20
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Editor/EditorFileActions.h"

#include <commctrl.h>
#include <span>
#include <utility>

#include "Application/Include/API/ApplicationAPI.h"
#include "Asset/AssetDB.h"
#include "Asset/AssetSystem.h"
#include "Asset/ModelImporter.h"
#include "Editor/Editor.h"
#include "Log/Logger.h"
#include "Scene/SceneSystem.h"
#include "Utility/Include/StringUtils.h"
#include "Utility/Include/WinFileSystem.h"

#pragma comment(lib, "Comctl32.lib")
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace Hestia
{
    namespace
    {
        constexpr const wchar_t* SCENE_EXTENSIONS[] = { L"scene" };
        constexpr const wchar_t* MODEL_EXTENSIONS[] = { L"fbx", L"obj", L"gltf", L"glb" };

        int ConfirmUnsavedChanges(HWND parent, const wchar_t* title, const wchar_t* question)
        {
            // 保存・破棄・中止をボタン名で示し、既定は Cancel にする
            const TASKDIALOG_BUTTON buttons[] = {
                { IDYES, L"Save" },
                { IDNO, L"Don't Save" },
                { IDCANCEL, L"Cancel" },
            };
            TASKDIALOGCONFIG dialog{};
            dialog.cbSize = sizeof(dialog);
            dialog.hwndParent = parent;
            dialog.pszWindowTitle = title;
            dialog.pszMainInstruction = question;
            dialog.pszMainIcon = TD_WARNING_ICON;
            dialog.cButtons = ARRAYSIZE(buttons);
            dialog.pButtons = buttons;
            dialog.nDefaultButton = IDCANCEL;

            int answer = IDCANCEL;
            if (FAILED(TaskDialogIndirect(&dialog, &answer, nullptr, nullptr)))
            {
                Logger::Error("Could not show the unsaved changes dialog");
                return IDCANCEL;
            }
            return answer;
        }

        std::string SelectAssetFile(WinFileSystem::DialogMode mode, const std::filesystem::path& root,
            std::span<const wchar_t* const> extensions)
        {
            std::filesystem::path selected;
            if (!WinFileSystem::ShowDialog(mode, root, extensions, selected))
                return {};

            // 選択されたファイルを Asset ルート相対のパスに変換する
            std::error_code error;
            const auto relative = std::filesystem::relative(selected, root, error);
            if (error || relative.empty() || relative.has_root_path() || *relative.begin() == L"..")
            {
                Logger::Warning("Choose a file inside the Asset root");
                return {};
            }

            return PathToUtf8(relative);
        }
    }

    void EditorFileActions::RegisterFileMenu(Editor& editor, HWND window, const ApplicationAPI& application,
        AssetDB& database, const AssetGuid& playSourceSceneGuid)
    {
        // 登録先のWindowはEditorの破棄前にコールバックを解放する
        m_editor = &editor;
        m_window = window;
        m_database = &database;
        m_playSourceSceneGuid = &playSourceSceneGuid;

        // Scene の読み込みと保存は、メニューからフレーム末尾の処理を予約する
        const bool openRegistered = application.RegisterMenuItem("File/OpenScene...", [](void* context)
        {
            auto& actions = *static_cast<EditorFileActions*>(context);
            if (!actions.m_editor->CanEditScene())
                return;
            const auto path = SelectAssetFile(WinFileSystem::DialogMode::OpenFile,
                actions.m_database->SourcePath("."), SCENE_EXTENSIONS);
            if (!path.empty())
                actions.OpenScene(path);
        }, this);
        const bool saveRegistered = application.RegisterMenuItem("File/Save", [](void* context)
        {
            static_cast<EditorFileActions*>(context)->Save();
        }, this);
        const bool saveAsRegistered = application.RegisterMenuItem("File/Save Scene As...", [](void* context)
        {
            static_cast<EditorFileActions*>(context)->SaveSceneAs();
        }, this);
        if (!openRegistered || !saveRegistered || !saveAsRegistered)
            Logger::Warning("Could not register Scene menu items");

        const bool importRegistered = application.RegisterMenuItem("File/Import Model...", [](void* context)
        {
            auto& actions = *static_cast<EditorFileActions*>(context);
            if (!actions.m_editor->CanEditScene())
                return;
            auto& database = *actions.m_database;
            const auto path = SelectAssetFile(WinFileSystem::DialogMode::OpenFile,
                database.SourcePath("."), MODEL_EXTENSIONS);
            if (!path.empty())
                ModelImporter::Import(database.SourcePath(path), database);
        }, this);
        if (!importRegistered)
            Logger::Warning("Could not register Import Model menu item");
    }

    void EditorFileActions::Save()
    {
        if (m_editor->CanEditScene())
            m_saveRequest = SaveMode::Current;
    }

    void EditorFileActions::SaveSceneAs()
    {
        if (m_editor->CanSaveScene())
            m_saveRequest = SaveMode::As;
    }

    bool EditorFileActions::SaveScene(bool saveAs)
    {
        if (!m_editor->CanSaveScene())
            return false;

        // 通常保存は現行 Scene を使い、初回と別名保存だけでパスを選ぶ
        const auto current = SceneSystem::GetCurrentScenePath();
        const bool choosePath = saveAs || current.empty();
        const auto path = choosePath
            ? SelectAssetFile(WinFileSystem::DialogMode::SaveFile, m_database->SourcePath("."), SCENE_EXTENSIONS)
            : std::string{};
        if (choosePath && path.empty())
            return false;

        // Pause中は実行結果の保存でStopの復元元を上書きしない
        const auto* target = choosePath ? m_database->FindByPath(path) : nullptr;
        if (m_editor->GetEditorState() == EditorState::Pause && target && target->guid == *m_playSourceSceneGuid)
        {
            Logger::Warning("Choose a different file to save the paused Scene: " + path);
            return false;
        }

        const bool updatesCurrent = !saveAs || (target && m_database->FindByPath(current) == target);
        if (!SceneSystem::SaveScene(path) || !SceneSystem::SerializeScene())
        {
            m_editor->SetActionMessage("Scene save failed. See Engine log.");
            return false;
        }
        if (updatesCurrent)
            m_sceneDirty = false;
        return true;
    }

    bool EditorFileActions::SaveAsset()
    {
        // 成功した書き出しだけを外し、残りの Asset も続けて保存する
        std::erase_if(m_unsavedAssets, [](const AssetGuid& guid) { return AssetSystem::Save(guid).has_value(); });
        if (!m_unsavedAssets.empty())
        {
            m_editor->SetActionMessage("Asset save failed. See Engine log.");
            return false;
        }
        return true;
    }

    void EditorFileActions::ForgetUnregisteredAssets()
    {
        std::erase_if(m_unsavedAssets, [this](const AssetGuid& guid) { return m_database->FindByGuid(guid) == nullptr; });
    }

    bool EditorFileActions::ProcessSaveRequest()
    {
        const auto request = std::exchange(m_saveRequest, std::nullopt);
        if (!request)
            return true;
        if (!SaveScene(*request == SaveMode::As) || !SaveAsset())
            return false;
        m_editor->SetActionMessage({});
        return true;
    }

    void EditorFileActions::OpenScene(std::string_view path)
    {
        if (m_editor->CanEditScene())
            m_sceneToOpen = path;
    }

    bool EditorFileActions::ProcessFileActions(const ApplicationAPI& application)
    {
        // 終了を優先し、拒否や書き込み失敗では同フレームの遷移も見送る
        const auto open = std::exchange(m_sceneToOpen, {});
        const bool close = std::exchange(m_closeRequested, false);
        if (!ProcessSaveRequest())
            return false;
        if (close)
        {
            if (m_sceneDirty || !m_unsavedAssets.empty())
            {
                const auto answer = ConfirmUnsavedChanges(m_window, L"Unsaved Changes",
                    L"Save changes before closing the Editor?");
                if (answer == IDCANCEL)
                    return false;
                if (answer == IDYES)
                {
                    // Play 中やビルド中は保存できないため、理由を示して終了を取りやめる
                    Save();
                    if (!m_saveRequest)
                    {
                        m_editor->SetActionMessage("Cannot save while playing or building. Stop and close again.");
                        return false;
                    }
                    if (!ProcessSaveRequest())
                        return false;
                }
            }
            application.RequestQuit();
            return false;
        }
        if (open.empty() || !m_editor->CanEditScene())
            return true;

        // 別の Scene を開く前に、今の Scene の未保存の変更を確認する
        if (m_sceneDirty)
        {
            const auto answer = ConfirmUnsavedChanges(m_window, L"Unsaved Scene",
                L"Save changes to the current Scene before opening another?");
            if (answer == IDCANCEL || (answer == IDYES && !SaveScene()))
                return false;
        }
        return SceneSystem::LoadScene(open);
    }
}
