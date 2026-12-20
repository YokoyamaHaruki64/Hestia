/*=============================================================================

 File   : SceneSystem.h
 Desc   : フレーム境界でのScene保存と切り替えを管理する。

------------------------------------------------------------------------------

 Date   : 2026/11/25
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _SCENE_SYSTEM_H_
#define _SCENE_SYSTEM_H_

#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "Serialize/SerializedEntity.h"
#include "Scene/SceneSettings.h"

namespace Hestia
{
    class AssetDB;
    struct GameRuntimeAPI;
    struct SceneScriptAttachment;

    /// @brief 同一World上で現在のSceneと保留要求を管理する。
    class SceneSystem
    {
    public:
        /// @brief 現在の Scene と保留中の保存・切り替え要求をリセットする。
        static void Finalize() noexcept;

        /// @brief Assetルート相対パスへ保存を予約する。
        /// @param path 保存先。空なら現在のScene、または新規保存先を使う。
        static bool SaveScene(std::string_view path = {});
        /// @brief Assetルート相対パスで切り替え要求を更新する。
        static bool LoadScene(std::string_view path);
        /// @brief フレーム末尾の反映後に、保留された保存を実行する。
        static bool SerializeScene();
        /// @brief 現在のScene設定を借用する。
        /// @return SceneSystemが所有する設定への参照。
        static const SceneSettings& GetSettings() noexcept;
        /// @brief Scene の空テクスチャをロードし、描画と保存で共通の GUID を設定する
        /// @param guid 空テクスチャの永続GUID。無効値は空設定として扱う。
        /// @return 設定を受理: true。Asset未解決でもGUIDを保持する。
        static bool SetSkyTexture(AssetGuid guid);

        /// @brief Sceneの空Materialをロードし、描画と保存で共通のGUIDを設定する
        /// @param guid 空Materialの永続GUID。無効値は組み込みの既定Materialを選ぶ。
        /// @return 設定を受理: true。指定されたAssetが未解決でもGUIDを保持する。
        static bool SetSkyMaterial(AssetGuid guid);

        /// @brief 保留されたSceneを読み、旧Sceneと入れ替える。
        /// @param reloaded 指定時は、Scene の再構築が完了した場合に true を返す。
        /// @param startScripts 追加確定後に Script の開始コールバックを呼ぶか。
        /// @return 要求なし、または復元成功時にtrue。読み込みか照合に失敗した場合はfalse（今のSceneを残す）
        static bool CheckScene(const AssetDB& database, const GameRuntimeAPI& runtimeAPI, void* runtime,
            bool* reloaded = nullptr, bool startScripts = true);
        /// @brief 現在の相対パスから拡張子を除いたファイル名を借用する。
        static std::string_view GetCurrentSceneName() noexcept;
        /// @brief 最後に復元まで完了したSceneのパス。
        static std::string_view GetCurrentScenePath() noexcept;
        /// @brief 最後に保存が成功したSceneの相対パス。保存前は空。
        static std::string_view GetLastSavedScenePath() noexcept;
        /// @brief 最後に保存した Scene の永続 ID を返す。
        static AssetGuid GetLastSavedSceneGuid() noexcept { return s_lastSavedSceneGuid; }

#if HESTIA_EDITOR
        /// @brief 対象 Entity に保存されている未登録 Script の GUID を返す。
        static std::vector<AssetGuid> GetMissingScriptGuids(EntityHandle entity);
#endif
#if HESTIA_EDITOR || HESTIA_TEST
        /// @brief 選択ルートの階層を Scene 保存と同じ形式で取得する
        static std::optional<std::vector<SerializedEntity>> CaptureEntityHierarchies(std::span<const EntityHandle> roots);
        /// @brief Edit 中の階層を指定した親の下に構築し、生成した Handle を返す
        static std::optional<InstantiatedEntityHierarchies> InstantiateEntityHierarchies(
            std::span<const SerializedEntity> roots, std::span<const EntityHandle> parents,
            const GameRuntimeAPI& runtimeAPI, void* runtime);
#endif

    private:
        // 静的状態だけを持つため生成させない
        SceneSystem() = delete;

        // Script の差分と未適用の入力を合わせ、ルートごとの保存データを作る。entities は roots 配下の全 Entity
        static std::optional<std::vector<SerializedEntity>> CaptureHierarchies(
            std::span<const EntityHandle> roots, std::span<const EntityHandle> entities);
        // Script を付けて保存値を書き込み、復元できなかった入力を s_unappliedScripts に残す
        static bool RestoreHierarchyScripts(std::span<const SceneScriptAttachment> scripts,
            const GameRuntimeAPI& runtimeAPI, void* runtime, std::string_view scope, bool startScripts);

        static AssetGuid s_currentSceneGuid;    // 最後に復元まで完了した Scene。空なら未ロード
        static std::string s_nextScenePath;     // CheckScene で読み込む正規化済みパス。空なら要求なし
        static std::string s_saveScenePath;     // SerializeScene の保存先。空なら現在または直近に保存した Scene
        static AssetGuid s_lastSavedSceneGuid;  // 未ロードのまま保存した場合も、次の空パス保存の対象にする
        static SceneSettings s_settings;
        static bool s_saveRequested;            // SaveScene で立て、SerializeScene で消費する

        // 復元できず、次回の保存へ引き継ぐ Script の入力
        struct UnappliedScript
        {
            SerializedScript data;
            bool missing = false;               // true は Script 型が未登録。false は一部のフィールドだけが未適用
        };

        static std::unordered_map<EntityHandle, std::vector<UnappliedScript>, EntityHandleHash> s_unappliedScripts;  // Scene の切り替えと保存時に整理する
    };
}

#endif // _SCENE_SYSTEM_H_
