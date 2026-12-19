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
        /// @return 初期化に成功した場合は true。
        bool Initialize(const ApplicationAPI& applicationAPI);

        /// @brief Engine が保持する機能を終了する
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
        bool LoadGame(const std::filesystem::path& executableDirectory);
        void UnloadGame();
        bool ReadRootPaths(const std::filesystem::path& executableDirectory);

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
        GameEngineAPI m_gameEngineAPI;
        HMODULE m_gameModule = nullptr;
        const GameRuntimeAPI* m_gameRuntimeAPI = nullptr;
        void* m_gameRuntime = nullptr;

        bool m_logInitialized = false;
        bool m_timeInitialized = false;
        bool m_timeAPIInitialized = false;
        bool m_graphicsInitialized = false;
        bool m_assetsInitialized = false;
        bool m_assetAPIInitialized = false;
        bool m_ecsInitialized = false;

        std::filesystem::path m_sdkRoot;
        std::filesystem::path m_gameProjectRoot;

        /*
        // System と Boundary API は各 System の設計・実装時に有効化する。
        AssetSystem m_assets;
        InputSystem m_input;
        AudioSystem m_audio;
        PhysicsSystem m_physics;

        AssetAPI m_assetAPI;
        GraphicsAPI m_graphicsAPI;
        InputAPI m_inputAPI;
        AudioAPI m_audioAPI;
        PhysicsAPI m_physicsAPI;

        */
    };
}

#endif // _ENGINE_H_
