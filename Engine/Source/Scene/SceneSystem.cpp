/*=============================================================================

 File   : SceneSystem.cpp
 Desc   : Sceneのスナップショット、全Entityの入れ替え、Script復元を調停する。

------------------------------------------------------------------------------

 Date   : 2026/11/25
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Scene/SceneSystem.h"

#include "Asset/AssetMetadata.h"
#include "Asset/AssetSystem.h"
#include "GameCore/Include/API/GameRuntimeAPI.h"
#include "Utility/Include/StringUtils.h"
#include "ECS/ECSSystem.h"
#include "Serialize/EntitySnapshot.h"
#include "Log/Logger.h"
#include "Serialize/EntityYamlReader.h"
#include "ECSProcess/Transform/EntityHierarchy.h"

#include <algorithm>
#include <unordered_set>
#include <utility>

namespace Hestia
{
    AssetGuid SceneSystem::s_currentSceneGuid;
    std::string SceneSystem::s_nextScenePath;
    std::string SceneSystem::s_saveScenePath;
    AssetGuid SceneSystem::s_lastSavedSceneGuid;
    SceneSettings SceneSystem::s_settings;
    bool SceneSystem::s_saveRequested = false;
    std::unordered_map<EntityHandle, std::vector<SceneSystem::UnappliedScript>, EntityHandleHash>
        SceneSystem::s_unappliedScripts;

    namespace
    {
        // 稼働中の AssetDB から Scene の相対パスを引く。未登録や未初期化なら空
        std::string_view FindScenePath(const AssetGuid& guid) noexcept
        {
            const auto* database = AssetSystem::GetActiveDatabase();
            const auto* info = database && guid ? database->FindByGuid(guid) : nullptr;
            return info ? std::string_view(info->path) : std::string_view{};
        }

        // Asset ルート内の .scene を指す相対パスへ正規化する。条件を満たさなければ空
        std::string NormalizeScenePath(std::string_view input)
        {
            const auto path = PathFromUtf8(input).lexically_normal();
            if (path.empty() || path.has_root_path() || *path.begin() == L".." ||
                ToLowerAscii(PathToUtf8(path.extension())) != ".scene")
                return {};

            return PathToUtf8(path);
        }
    }

    void SceneSystem::Finalize() noexcept
    {
        // Engine の再初期化に前回の Scene や要求を引き継がないようにする
        s_currentSceneGuid = {};
        s_nextScenePath.clear();
        s_saveScenePath.clear();
        s_lastSavedSceneGuid = {};
        s_settings = {};
        s_saveRequested = false;
        s_unappliedScripts.clear();
    }

    std::string_view SceneSystem::GetCurrentScenePath() noexcept
    {
        return FindScenePath(s_currentSceneGuid);
    }

    std::string_view SceneSystem::GetLastSavedScenePath() noexcept
    {
        return FindScenePath(s_lastSavedSceneGuid);
    }

    std::string_view SceneSystem::GetCurrentSceneName() noexcept
    {
        // 正規化済みの相対パスからファイル名を切り出す
        auto name = GetCurrentScenePath();
        const auto separator = name.rfind('/');
        if (separator != std::string_view::npos)
            name.remove_prefix(separator + 1);
        return name.substr(0, name.rfind('.'));
    }

    bool SceneSystem::SaveScene(std::string_view path)
    {
        // 空の要求はロード済みSceneか直近に保存した未ロードのSceneを対象にする
        auto normalized = path.empty() ? std::string{} : NormalizeScenePath(path);
        if (!path.empty() && normalized.empty())
            return false;

        s_saveScenePath = std::move(normalized);
        s_saveRequested = true;
        return true;
    }

    bool SceneSystem::LoadScene(std::string_view path)
    {
        auto normalized = NormalizeScenePath(path);
        if (normalized.empty())
            return false;

        s_nextScenePath = std::move(normalized);
        return true;
    }

    bool SceneSystem::SerializeScene()
    {
        // 要求を先に消費し、失敗しても次フレームで再試行しない
        if (!std::exchange(s_saveRequested, false))
            return true;

        // 保存先の指定がなければ、ロード済みの Scene か直近に保存した Scene を使う
        auto path = std::exchange(s_saveScenePath, {});
        if (path.empty())
            path = s_currentSceneGuid ? GetCurrentScenePath() : GetLastSavedScenePath();

        const auto fail = [&](std::string_view reason)
        {
            Logger::Error("Could not save Scene '" + path + "': " + std::string(reason));
            return false;
        };
        if (!ECSSystem::GetRegistry())
            return fail("ComponentRegistry is unavailable");

        // ルートとScript照会用のHandleを同じChunk走査で集める
        std::vector<EntityHandle> roots;
        std::vector<EntityHandle> entities;
        EntityHierarchy::CollectRoots(roots, &entities);

        // すでに破棄された Entity の未適用データを、Scene 保存時に整理する
        std::erase_if(s_unappliedScripts, [](const auto& entry) { return !ECSSystem::IsLive(entry.first); });
        auto snapshots = CaptureHierarchies(roots, entities);
        if (!snapshots)
            return fail("Could not capture Entity hierarchies");

        // 永続化は AssetSystem に任せ、自動命名したパスも次の保存で選べるようにする
        auto saved = AssetSystem::Save(*snapshots, path, s_settings);
        if (!saved)
            return false;
        s_lastSavedSceneGuid = AssetSystem::GetActiveDatabase()->FindByPath(*saved)->guid;
        return true;
    }

    const SceneSettings& SceneSystem::GetSettings() noexcept
    {
        return s_settings;
    }

    bool SceneSystem::SetSkyTexture(AssetGuid guid)
    {
        // ロードに失敗しても Scene の設定には指定された GUID を記録する
        s_settings.skyTexture = guid;
        if (guid)
            AssetSystem::Load<Texture>(guid);
        return true;
    }

    bool SceneSystem::SetSkyMaterial(AssetGuid guid)
    {
        // 省略時は組み込みMaterialを選び、明示されたGUIDは未解決でも保存値に残す
        const auto material = guid ? AssetSystem::Load<Material>(guid) :
            AssetSystem::Load<Material>("Materials/Default_Sky.material");
        s_settings.skyMaterial = guid ? guid : AssetSystem::GetReference(material);
        return true;
    }

    std::optional<std::vector<SerializedEntity>> SceneSystem::CaptureHierarchies(
        std::span<const EntityHandle> roots, std::span<const EntityHandle> entities)
    {
        // 対象の Script を一度照会し、各ルートの保存へ同じ結果を渡す
        auto scripts = EntitySnapshot::QueryScriptAttachments(entities, ScriptQueryMode::Overrides);
        if (!scripts)
            return std::nullopt;

        // 現在値の差分を優先し、適用できなかった入力も次回の保存へ引き継ぐ
        for (const auto entity : entities)
        {
            const auto unapplied = s_unappliedScripts.find(entity);
            if (unapplied == s_unappliedScripts.end())
                continue;
            auto& savedScripts = (*scripts)[entity];
            for (const auto& entry : unapplied->second)
            {
                const auto& data = entry.data;
                const auto found = std::ranges::find(savedScripts, data.guid, &SerializedScript::guid);
                if (found == savedScripts.end())
                    savedScripts.push_back(data);
                else
                {
                    for (const auto& [name, value] : data.fields)
                        found->fields.try_emplace(name, value);
                }
            }
        }

        // ルートごとに Entity 階層と Script を保存データへ変換する
        std::vector<SerializedEntity> snapshots;
        snapshots.reserve(roots.size());
        for (const auto root : roots)
        {
            auto snapshot = EntitySnapshot::Capture(root, *scripts);
            if (!snapshot)
                return std::nullopt;
            snapshots.push_back(std::move(*snapshot));
        }

        return snapshots;
    }

    bool SceneSystem::CheckScene(const AssetDB& database, const GameRuntimeAPI& runtimeAPI, void* runtime,
        bool* reloaded, bool startScripts)
    {
        // 切り替え要求を消費する。失敗しても同じ要求を再試行しない
        if (reloaded != nullptr)
            *reloaded = false;
        auto path = std::exchange(s_nextScenePath, {});
        if (path.empty())
            return true;

        const auto fail = [&](std::string_view reason)
        {
            Logger::Error("Could not restore Scene '" + path + "': " + std::string(reason));
            return false;
        };

        // AssetDBでは索引だけを引き、復元元は要求のたびにファイルから読み直す
        const auto* info = database.FindByPath(path);
        if (!info || info->type != AssetType::Scene || info->builtin)
            return fail("Scene path is not registered in the game Assets");
        const auto scene = EntityYamlReader::LoadSceneSnapshot(PathFromUtf8(database.SourcePath(*info)));
        if (!scene)
            return fail("Invalid Scene data");

        // 準備：旧Sceneを消す前に保存データをRegistryと照合する。失敗したら今のSceneとGUIDを残す
        if (!EntitySnapshot::Validate(scene->roots))
            return fail("Entity data does not match the registered Components");

        // 旧Scriptを終了する間は旧Entityを保持し、その後に全Entityを入れ替える
        if (!ECSSystem::ClearSceneEntities(runtime, runtimeAPI.ClearSceneScripts))
            return fail("Could not clear the previous Scene");
        s_unappliedScripts.clear();

        // 適用：検証済みのデータを作るだけにする。ここでの失敗はEngineの不具合のため、途中のWorldで続けずに終了する
        std::vector<SceneScriptAttachment> scripts;
        if (!EntitySnapshot::Instantiate(scene->roots, scripts))
            Logger::Fatal("Could not instantiate the validated Scene '" + path + "'");
        if (!RestoreHierarchyScripts(scripts, runtimeAPI, runtime, "Scene '" + path + "'", startScripts))
            Logger::Fatal("Could not commit the Scripts of Scene '" + path + "'");

        // 全 Entity と Script の復元が済んでから、現在の Scene と設定を切り替える
        s_currentSceneGuid = info->guid;
        s_settings = scene->settings;
        SetSkyTexture(s_settings.skyTexture);
        SetSkyMaterial(s_settings.skyMaterial);
        if (reloaded != nullptr)
            *reloaded = true;
        return true;
    }

    bool SceneSystem::RestoreHierarchyScripts(std::span<const SceneScriptAttachment> scripts,
        const GameRuntimeAPI& runtimeAPI, void* runtime, std::string_view scope, bool startScripts)
    {
        // 他のEntityや親子関係が使える状態でScriptを生成する
        for (const auto& script : scripts)
        {
            const auto& data = *script.script;
            const auto result = runtimeAPI.AttachSceneScript(runtime, script.entity, data.guid);

            // 未登録の型と付与に失敗した Script は、保存データを失わないよう missing として残し、他の Script の復元を続ける
            if (result == SceneScriptResult::UnknownType || result == SceneScriptResult::Failed)
            {
                Logger::Error(std::string(scope) + ": Entity " + std::to_string(script.entity.index) +
                    (result == SceneScriptResult::UnknownType ? " references unregistered Script " : " could not attach Script ") +
                    AssetMetadata::FormatGuid(data.guid));
                s_unappliedScripts[script.entity].push_back({ data, true });
                continue;
            }

            // 追加予約中の実体へ名前で書き込み、開始後に上書きすることを防ぐ
            SerializedScript unapplied{ data.guid };
            for (const auto& [name, value] : data.fields)
            {
                if (runtimeAPI.WriteScriptField(runtime, script.entity, data.guid, name, value))
                    continue;

                Logger::Warning(std::string(scope) + ": Entity " + std::to_string(script.entity.index) +
                    " could not restore Script field '" + name + "' (" + AssetMetadata::FormatGuid(data.guid) + ")");
                unapplied.fields.emplace(name, value);
            }
            if (!unapplied.fields.empty())
                s_unappliedScripts[script.entity].push_back({ std::move(unapplied), false });
        }
        // 全 Script の追加を確定し、指定があれば開始コールバックを呼ぶ
        if (!runtimeAPI.FlushScripts(runtime, startScripts))
        {
            Logger::Error(std::string(scope) + ": Could not commit Script attachments");
            return false;
        }
        return true;
    }

#if HESTIA_EDITOR || HESTIA_TEST
    std::optional<std::vector<SerializedEntity>> SceneSystem::CaptureEntityHierarchies(std::span<const EntityHandle> roots)
    {
        // 親も選択されている Entity は親の階層に含め、入力順でルートを確定する
        const std::unordered_set<EntityHandle, EntityHandleHash> selected(roots.begin(), roots.end());
        std::unordered_set<EntityHandle, EntityHandleHash> visited;
        std::vector<EntityHandle> normalized;
        for (const auto root : roots)
        {
            if (!visited.insert(root).second)
                continue;
            if (!ECSSystem::GetLiveEntitySlot(root))
                return std::nullopt;
            auto parent = EntityHierarchy::GetParent(root);
            while (parent.IsValid() && !selected.contains(parent))
                parent = EntityHierarchy::GetParent(parent);
            if (!parent.IsValid())
                normalized.push_back(root);
        }

        // Scene 保存と同じ Script 照会を、指定された階層だけに行う
        return CaptureHierarchies(normalized, EntityHierarchy::GetAllHierarchy(normalized));
    }

    std::optional<InstantiatedEntityHierarchies> SceneSystem::InstantiateEntityHierarchies(
        std::span<const SerializedEntity> roots, std::span<const EntityHandle> parents,
        const GameRuntimeAPI& runtimeAPI, void* runtime)
    {
        InstantiatedEntityHierarchies result;
        std::vector<SceneScriptAttachment> scripts;
        if (!EntitySnapshot::Instantiate(roots, scripts, parents, &result))
            return std::nullopt;
        if (RestoreHierarchyScripts(scripts, runtimeAPI, runtime, "Entity hierarchy", false))
            return result;

        // 既存の World を残し、新しく作った階層だけをフレーム末尾の破棄へ送る
        for (const auto root : result.roots)
            ECSSystem::DestroyEntity(root);
        for (const auto entity : result.entities)
            s_unappliedScripts.erase(entity);
        return std::nullopt;
    }
#endif

#if HESTIA_EDITOR
    std::vector<AssetGuid> SceneSystem::GetMissingScriptGuids(EntityHandle entity)
    {
        std::vector<AssetGuid> guids;
        const auto found = s_unappliedScripts.find(entity);
        if (found != s_unappliedScripts.end())
        {
            for (const auto& entry : found->second)
            {
                if (entry.missing)
                    guids.push_back(entry.data.guid);
            }
        }
        return guids;
    }
#endif
}
