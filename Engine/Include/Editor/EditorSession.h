/*=============================================================================

 File   : EditorSession.h
 Desc   : Editor の Edit／Play の遷移と、Scene の退避・復元の手順を定義する。

------------------------------------------------------------------------------

 Date   : 2026/12/20
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _EDITOR_SESSION_H_
#define _EDITOR_SESSION_H_

#include <filesystem>
#include <string>

#include "Editor/EditorState.h"
#include "Editor/GameBuildController.h"
#include "Engine/Include/API/AssetTypes.h"

namespace Hestia
{
    class Editor;

    /// @brief Editor が Engine へ要求できる操作。Engine が自身を結び付けて渡す
    struct EditorEngineOperations
    {
        void* engine = nullptr;
        /// @brief Game.dll をアンロードして読み直す。差し替え指定時は Game_raw.dll を Game.dll へ写してから読む
        /// @return 成功: 空 / 失敗: 理由（Runtime は読み込まれていない）
        std::string (*ReloadGame)(void* engine, bool replaceDll) = nullptr;
        /// @brief 保存した Scene を復元する。Play なら時刻を初期化し、初期の Script を開始する
        bool (*RestoreScene)(void* engine, const AssetGuid& scene, bool play) = nullptr;
        /// @brief 復元に失敗した Runtime を手放し、Script のない World で保存しないようにする
        void (*UnloadGame)(void* engine) = nullptr;
    };

    /// @brief Edit／Play の遷移、Pause 中の Step、Play と Compile のための保存・ビルド・再ロード・復元を順に行う
    class EditorSession
    {
    public:
        /// @brief Editor と Engine の操作を借用し、ビルド管理を準備する
        /// @param editor Engine が所有し、本 Session より長く生存する Editor
        void Initialize(Editor& editor, const EditorEngineOperations& engine, const std::filesystem::path& sdkRoot,
            const std::filesystem::path& gameProjectRoot, const std::filesystem::path& executableDirectory);

        /// @brief 実行中のビルドの借用を終える
        void Finalize();

        /// @brief Editor の遷移要求とビルドの完了を処理する
        /// @param runtimeLoaded GameRuntime が読み込まれているか
        /// @return 今回のフレームの Scene の切り替えを保留する（遷移・ビルド中・Runtime なし）: true
        bool ProcessRequests(bool runtimeLoaded);

        /// @brief このフレームでゲームを更新するか（Play、または Pause 中の Step）
        bool ShouldUpdate() const;

        /// @brief Step の要求を通常更新の後で消費する
        void FinishFrame() noexcept { m_step.FinishFrame(); }

        /// @brief Play・Compile で保存した Scene。Play 中のメニューが保存先を参照する
        const AssetGuid& GetPlaySourceSceneGuid() const noexcept { return m_editSceneGuid; }

    private:
        // Play・Compile の前に Scene を保存し、ビルドするか、最新ならそのまま再ロードへ進む
        bool Prepare(EditorState target, bool runtimeLoaded);
        // ビルドの完了後に DLL を比較し、差分の有無を再ロードへ渡す
        void CompleteBuild(EditorState target, bool runtimeLoaded);
        // DLL を読み直して保存した Scene を復元し、成功した時点でモードを確定する
        void Reload(EditorState target, bool replaceDll);
        // 保存した Scene を復元し、Editor の選択と表示を新しい World に合わせる
        bool Restore(EditorState state);

        Editor* m_editor = nullptr;                 // Engine が所有する Editor の借用
        EditorEngineOperations m_engine;
        GameBuildController m_build;
        EditorFrameStep m_step;
        EditorState m_buildTarget = EditorState::Edit; // ビルドの完了後に入るモード
        AssetGuid m_editSceneGuid;                  // Play・Compile で保存した Scene。Stop と再ロード後の復元に使う
    };
}

#endif // _EDITOR_SESSION_H_
