/*=============================================================================

 File   : EditorFileActions.h
 Desc   : Editor の保存・Scene を開く操作・File メニュー・未保存の確認を定義する。

------------------------------------------------------------------------------

 Date   : 2026/12/20
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _EDITOR_FILE_ACTIONS_H_
#define _EDITOR_FILE_ACTIONS_H_

#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>

#include "Engine/Include/API/AssetTypes.h"
#include "Utility/Include/WindowsHeaders.h"

namespace Hestia
{
    class AssetDB;
    class Editor;
    struct ApplicationAPI;

    /// @brief 未保存の Scene と Asset の印、保存と Scene を開く要求を持ち、World の確定後にまとめて処理する
    class EditorFileActions
    {
    public:
        /// @brief File メニューを登録する。AssetDB と Stop の復元先はメニューの寿命中に借用する
        /// @param editor 本 Actions を所有する Editor。編集できる状態の判定と結果の表示に使う
        void RegisterFileMenu(Editor& editor, HWND window, const ApplicationAPI& application, AssetDB& database,
            const AssetGuid& playSourceSceneGuid);

        /// @brief File メニューで登録した AssetDB。登録前は nullptr
        AssetDB* GetDatabase() const noexcept { return m_database; }

        /// @brief 現在の Scene と未保存 Asset の書き出しを予約する
        void Save();
        /// @brief 別名の Scene と未保存 Asset の書き出しを予約する
        void SaveSceneAs();
        /// @brief 確定済み World を保存する。別名か、Scene が未保存ならパスを選ぶ
        bool SaveScene(bool saveAs = false);
        /// @brief 予約した保存を処理する。予約がなければ true
        bool ProcessSaveRequest();
        /// @brief Scene を開く操作を予約する
        void OpenScene(std::string_view path);
        /// @brief Editor の終了を予約する。未保存の変更があれば処理時に確認する
        void RequestClose() noexcept { m_closeRequested = true; }
        /// @brief 保存・Scene 切り替え・終了を World の確定後に処理する
        /// @return 同じフレームの Scene の遷移を続けてよい: true
        bool ProcessFileActions(const ApplicationAPI& application);

        void MarkSceneDirty() noexcept { m_sceneDirty = true; }
        /// @brief 今の Scene に未保存の変更があるか。あれば別の Scene を開くときに確認のダイアログが出る
        bool IsSceneDirty() const noexcept { return m_sceneDirty; }
        void MarkAssetDirty(AssetGuid guid) { m_unsavedAssets.insert(guid); }
        /// @brief Scene の再構築で、未保存の印を外す
        void ClearSceneDirty() noexcept { m_sceneDirty = false; }
        /// @brief 削除などで AssetDB から外れた Asset を、未保存の集合からも外す
        void ForgetUnregisteredAssets();

    private:
        enum class SaveMode { Current, As };

        // 未保存の Asset を書き出す。成功したものだけ印を外し、残りも続けて保存する
        bool SaveAsset();

        Editor* m_editor = nullptr;                 // 所有元の Editor
        HWND m_window = nullptr;                    // 確認ダイアログの親
        AssetDB* m_database = nullptr;              // Engine が所有する AssetDB の借用
        const AssetGuid* m_playSourceSceneGuid = nullptr; // Play・Compile で保存した Scene。Pause 中の上書きを防ぐ
        std::unordered_set<AssetGuid, AssetGuid::Hash> m_unsavedAssets;
        std::optional<SaveMode> m_saveRequest;
        std::string m_sceneToOpen;
        bool m_sceneDirty = false;
        bool m_closeRequested = false;
    };
}

#endif // _EDITOR_FILE_ACTIONS_H_
