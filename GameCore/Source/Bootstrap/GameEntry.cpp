/*=============================================================================

 File   : GameEntry.cpp
 Desc   : Game.dll の公開入口と GameRuntime の起動・終了を定義する。

------------------------------------------------------------------------------

 Date   : 2026/11/18
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"

#include "Runtime/GameRuntime.h"
#include "Runtime/GameSetup.h"

extern "C" HESTIA_GAME_API const Hestia::GameRuntimeAPI* GetGameRuntimeAPI()
{
    using HestiaGame::Detail::GameRuntime;
    using HestiaGame::Detail::ScriptPhase;

    static const Hestia::GameRuntimeAPI api{
        .Create = [](const Hestia::GameEngineAPI* engineAPI) -> void*
        {
            // 型登録を完了し、初期配置はEngineの起動Sceneに委ねる
            return GameRuntime::Create(engineAPI, &HestiaGame::Setup::RegisterScripts);
        },
        .Destroy = [](void* handle)
        {
            auto* runtime = static_cast<GameRuntime*>(handle);
            runtime->Finalize();
            delete runtime;
        },
        .FixedUpdate = [](void* handle) { static_cast<GameRuntime*>(handle)->Run(ScriptPhase::FixedUpdate); },
        .Update = [](void* handle) { static_cast<GameRuntime*>(handle)->Run(ScriptPhase::Update); },
        .LateUpdate = [](void* handle) { static_cast<GameRuntime*>(handle)->Run(ScriptPhase::LateUpdate); },
        .EndFrame = [](void* handle) { static_cast<GameRuntime*>(handle)->EndFrame(); },
        .QueryAttachedScripts = [](void* handle, const Hestia::EntityHandle* entities, size_t count,
            Hestia::ScriptQueryMode mode, void* context, Hestia::ScriptAttachmentVisitor visitor)
        {
            return static_cast<GameRuntime*>(handle)->QueryAttachedScripts(entities, count, mode, context, visitor);
        },
        .ReadScriptField = [](void* handle, Hestia::EntityHandle entity, Hestia::AssetGuid guid,
            std::string_view name, void* context, Hestia::ScriptFieldVisitor visitor)
        {
            return static_cast<GameRuntime*>(handle)->ReadScriptField(entity, guid, name, context, visitor);
        },
        .WriteScriptField = [](void* handle, Hestia::EntityHandle entity, Hestia::AssetGuid guid,
            std::string_view name, const Hestia::SerializedValue& value)
        {
            return static_cast<GameRuntime*>(handle)->WriteScriptField(entity, guid, name, value);
        },
        .AttachSceneScript = [](void* handle, Hestia::EntityHandle entity, Hestia::AssetGuid guid)
        {
            return static_cast<GameRuntime*>(handle)->AttachSceneScript(entity, guid);
        },
        .FlushScripts = [](void* handle, bool startScripts)
        {
            return static_cast<GameRuntime*>(handle)->FlushScripts(startScripts);
        },
        .ClearSceneScripts = [](void* handle) { static_cast<GameRuntime*>(handle)->ClearSceneScripts(); },
        .QueryRegisteredScripts = [](void* handle, void* context, Hestia::RegisteredScriptVisitor visitor)
        {
            static_cast<GameRuntime*>(handle)->QueryRegisteredScripts(context, visitor);
        },
        .DetachSceneScript = [](void* handle, Hestia::EntityHandle entity, Hestia::AssetGuid guid)
        {
            return static_cast<GameRuntime*>(handle)->DetachSceneScript(entity, guid);
        },
    };
    return &api;
}
