/*=============================================================================

 File   : Engine.h
 Desc   : Engine クラスと所有するサブシステムの更新処理を宣言する。

------------------------------------------------------------------------------

 Date   : 2026/10/06
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _ENGINE_H_
#define _ENGINE_H_

#include "API/EngineAPI.h"
#include "API/GameEngineAPI.h"
#include "Time/TimeSystem.h"
#include "API/TimeAPI.h"
#include "Log/LogSystem.h"
#include "API/LogAPI.h"
#include "Graphics/GraphicsSystem.h"
#include "Asset/AssetSystem.h"
#include "API/AssetAPI.h"
#include "API/InputAPI.h"
#include "API/SceneAPI.h"
#include "ECS/ECSSystem.h"

#if HESTIA_EDITOR
#include "Editor/Editor.h"
#endif

namespace Hestia
{
    /// @brief System の更新と Application からの通知を取りまとめる Engine。
    /// 
    /// EngineAPI の入口だけがこの型を保持し、共有 Header には実体を公開しない。
    /// ログの受付・出力と時間値の更新を管理する。
    class Engine
    {
    public:
        Engine() = default;
        ~Engine();

        /// @brief Application API を保持し、Engine を利用可能にする。
        /// @param applicationAPI Application から渡された共有 API。
        /// @note 初期化の失敗からは回復せず、失敗した場所で Fatal を呼んで終了する
        void Initialize(const ApplicationAPI& applicationAPI);

        /// @brief Engine が保持する機能を終了する。デストラクターから一度だけ呼ばれる
        void Finalize();

        /// @brief Window Message を有効な System へ配送する。
        /// @param hwnd メッセージを受け取った Window。
        /// @param message Window Message 識別子。
        /// @param wParam メッセージの追加情報。
        /// @param lParam メッセージの追加情報。
        WindowMessageResult ProcessMessage(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);

        /// @brief 固定刻みの更新を有効な System へ配送する。
        /// @param deltaTime 固定更新の経過時間（秒）。
        void FixedUpdate(float deltaTime);

        /// @brief フレーム更新を有効な System へ配送する。
        /// @param deltaTime フレームの経過時間（秒）。
        void FrameExecute(float deltaTime);

    private:
        // Game.dllを開いてGameRuntimeを作る。成功: 空 / 失敗: 理由（呼び出し元が起動時はFatal、再ロードはErrorにする）
        std::string LoadGame(const std::filesystem::path& executableDirectory);
        void UnloadGame();
        // HestiaPaths.txtからゲームとSDKのルートを読む。読めない場合はFatal
        void ReadRootPaths(const std::filesystem::path& executableDirectory);

#if HESTIA_EDITOR
        bool ProcessEditorRequests();
        bool PrepareEditorSession(EditorState target);
        void PollGameBuild();
        void CompleteGameBuild(EditorState target);
        void ReloadEditorGame(EditorState target, bool replaceDll);
        bool RestoreEditorScene(EditorState state);
#endif

        ApplicationAPI m_applicationAPI;

        LogSystem m_log;
        LogAPI m_logAPI;

        TimeSystem m_time;
        TimeAPI m_timeAPI;
#if HESTIA_EDITOR
        Editor m_editor;
        EditorFrameStep m_editorStep;
        std::uint64_t m_nextProfileFrameId = 0;
        std::uint64_t m_nextLiveProfileFrameId = 0;
        std::uint64_t m_profileFrameId = 0;
        std::uint64_t m_previousProfileFrameId = 0;
        ProfileRecordMode m_previousProfileMode = ProfileRecordMode::Off;
        HANDLE m_gameBuildProcess = nullptr;
        EditorState m_gameBuildTarget = EditorState::Edit;
        AssetGuid m_editSceneGuid;
        std::filesystem::path m_editorExecutableDirectory;
        bool m_canBuildGame = false;
#endif
        GraphicsSystem m_graphics;
        AssetSystem m_assets;
        AssetAPI m_assetAPI;
        ECSSystem m_ecs;
        EntityAPI m_entityAPI;
        SceneAPI m_sceneAPI;
        InputAPI m_inputAPI;
        GameEngineAPI m_gameEngineAPI;
        HMODULE m_gameModule = nullptr;
        const GameRuntimeAPI* m_gameRuntimeAPI = nullptr;
        void* m_gameRuntime = nullptr;

        std::filesystem::path m_sdkRoot;
        std::filesystem::path m_gameProjectRoot;
    };
}

#endif // _ENGINE_H_
