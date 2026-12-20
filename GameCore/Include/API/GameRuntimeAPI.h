/*=============================================================================

 File   : GameRuntimeAPI.h
 Desc   : Engine と Game の間で使う関数テーブルを定義する。

------------------------------------------------------------------------------

 Date   : 2026/11/13
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _GAME_CORE_GAME_RUNTIME_API_H_
#define _GAME_CORE_GAME_RUNTIME_API_H_

#include "Engine/Include/API/EntityHandle.h"

#include <cstddef>
#include <cstdint>
#include <string_view>

// Game.dll の公開の指定。テスト時は Game を静的に組み込むため指定しない。HESTIA_GAME_EXPORTS は Game.dll のビルド時に定義される
#if defined(HESTIA_TEST) && HESTIA_TEST
#define HESTIA_GAME_API
#elif defined(HESTIA_GAME_EXPORTS)
#define HESTIA_GAME_API __declspec(dllexport)
#else
#define HESTIA_GAME_API __declspec(dllimport)
#endif

namespace Hestia
{
    struct AssetGuid;
    struct GameEngineAPI;
    struct ScriptFieldValue;
    struct SerializedValue;

    /// @brief アタッチ照会で各 Script に含めるフィールドの範囲。
    enum class ScriptQueryMode : std::uint8_t { AttachmentsOnly = 0, All = 1, Overrides = 2 };

    using ScriptFieldVisitor = void (*)(void*, const ScriptFieldValue&);
    using ScriptAttachmentVisitor = void (*)(void*, EntityHandle, AssetGuid,
        std::string_view, const ScriptFieldValue*, std::size_t);
    using ScriptAttachmentQuery = bool (*)(void*, const EntityHandle*, std::size_t, ScriptQueryMode,
        void*, ScriptAttachmentVisitor);
    using RegisteredScriptVisitor = void (*)(void*, AssetGuid, std::string_view);

    enum class SceneScriptResult { Attached, UnknownType, Failed };

    /// @brief Game 内の Runtime を Engine から操作する関数テーブル。
    struct GameRuntimeAPI
    {
        // 古い DLL のテーブルを参照する前に先頭の ABI 版を照合する
        static constexpr std::uint64_t ABI_VERSION = 2;
        std::uint64_t abiVersion = ABI_VERSION;

        /// @brief 初期化済み Runtime の不透明ハンドルを返す。失敗時は nullptr。
        void* (*Create)(const GameEngineAPI*) = nullptr;
        /// @brief Script を終了してから、指定した Runtime を破棄する。
        void (*Destroy)(void*) = nullptr;
        void (*FixedUpdate)(void*) = nullptr;
        void (*Update)(void*) = nullptr;
        void (*LateUpdate)(void*) = nullptr;
        /// @brief ECS の実体破棄前に Script の寿命と次フレームの実行対象を確定する。
        void (*EndFrame)(void*) = nullptr;
        /// @brief アタッチ済み Script を列挙する。名前と値は visitor の間だけ有効。
        ScriptAttachmentQuery QueryAttachedScripts = nullptr;
        /// @brief 指定フィールドがあれば visitor に値を渡す。値は visitor の間だけ有効。
        bool (*ReadScriptField)(void*, EntityHandle, AssetGuid, std::string_view, void*, ScriptFieldVisitor) = nullptr;
        /// @brief 指定フィールドに変換可能な値を書き込む。未確定の Scene Script も対象。
        bool (*WriteScriptField)(void*, EntityHandle, AssetGuid, std::string_view, const SerializedValue&) = nullptr;
        /// @brief GUIDから既定のScriptを生成し、追加を予約する。
        SceneScriptResult (*AttachSceneScript)(void*, EntityHandle, AssetGuid) = nullptr;
        /// @brief 新SceneのScriptの追加を確定する。
        bool (*FlushScripts)(void*, bool startScripts) = nullptr;
        /// @brief 登録を維持したまま旧SceneのScriptを終了して解放する。
        void (*ClearSceneScripts)(void*) = nullptr;
        /// @brief 登録済み Script の GUID とクラス名を列挙する。名前は visitor の間だけ借用する。
        void (*QueryRegisteredScripts)(void*, void*, RegisteredScriptVisitor) = nullptr;
        /// @brief 対象 Entity から指定 GUID の Script だけを取り除く。
        bool (*DetachSceneScript)(void*, EntityHandle, AssetGuid) = nullptr;
    };
}

/// @brief Game の生存中に利用できる Runtime API テーブルを返す。
extern "C" HESTIA_GAME_API const Hestia::GameRuntimeAPI* GetGameRuntimeAPI();

#endif // _GAME_CORE_GAME_RUNTIME_API_H_
