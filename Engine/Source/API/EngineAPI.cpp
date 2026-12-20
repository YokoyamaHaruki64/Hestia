/*=============================================================================

 File   : EngineAPI.cpp
 Desc   : Engine API テーブルと Engine の生成・呼び出し境界を実装する。

------------------------------------------------------------------------------

 Date   : 2026/10/06
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Engine.h"

namespace Hestia
{
    namespace
    {
        // Engineを生成・初期化し、所有権を不透明なHandleとしてApplicationへ渡す
        EngineHandle CreateEngine(const ApplicationAPI* applicationAPI)
        {
            if (applicationAPI == nullptr)
                return nullptr;

            // 初期化に失敗した Engine は unique_ptr の破棄で Finalize される
            std::unique_ptr<Engine> engine(new (std::nothrow) Engine());
            if (engine == nullptr || !engine->Initialize(*applicationAPI))
                return nullptr;

            return engine.release();
        }

        // CreateEngineで渡した所有権を受け取り、Engineを破棄する
        void DestroyEngine(EngineHandle engineHandle)
        {
            // デストラクタが Finalize を呼ぶ。null の delete は何もしない
            delete static_cast<Engine*>(engineHandle);
        }

        // 以下はHandleをEngineへ戻して各処理へ委譲する。null Handleは何もしない
        WindowMessageResult ProcessEngineMessage(EngineHandle engineHandle, HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
        {
            if (engineHandle == nullptr)
                return {};

            return static_cast<Engine*>(engineHandle)->ProcessMessage(hwnd, message, wParam, lParam);
        }

        void FixedUpdateEngine(EngineHandle engineHandle, float deltaTime)
        {
            if (engineHandle != nullptr)
                static_cast<Engine*>(engineHandle)->FixedUpdate(deltaTime);
        }

        void ExecuteEngineFrame(EngineHandle engineHandle, float deltaTime)
        {
            if (engineHandle != nullptr)
                static_cast<Engine*>(engineHandle)->FrameExecute(deltaTime);
        }

        // GetEngineAPIが返す、プロセス内で共有する関数テーブル
        constexpr EngineAPI ENGINE_API_TABLE
        {
            &CreateEngine,
            &DestroyEngine,
            &ProcessEngineMessage,
            &FixedUpdateEngine,
            &ExecuteEngineFrame
        };
    }

}

extern "C" HESTIA_ENGINE_API const Hestia::EngineAPI* GetEngineAPI()
{
    return &Hestia::ENGINE_API_TABLE;
}
