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
#include "Engine/Include/API/GameRuntimeAPI.h"
#include "Utility/Include/StringUtils.h"
#include "ECS/ECSSystem.h"
#include "Log/Logger.h"
#include "Serialize/EntityYamlReader.h"
#include "Transform/TransformData.h"

#include <array>
#include <algorithm>
#include <utility>

namespace Hestia
{
    AssetGuid SceneSystem::s_currentSceneGuid;
    std::string SceneSystem::s_nextScenePath;
    std::string SceneSystem::s_saveScenePath;
    AssetGuid SceneSystem::s_lastSavedSceneGuid;
    bool SceneSystem::s_saveRequested = false;
    std::unordered_map<EntityHandle, std::vector<SceneSystem::UnappliedScript>, EntityHandleHash>
        SceneSystem::s_unappliedScripts;

    namespace
    {
        std::string_view FindScenePath(const AssetGuid& guid) noexcept
        {
            const auto* database = AssetSystem::GetActiveDatabase();
            const auto* info = database && guid ? database->FindByGuid(guid) : nullptr;
            return info ? std::string_view(info->m_path) : std::string_view{};
        }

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
        if (!std::exchange(s_saveRequested, false))
            return true;

        auto path = std::exchange(s_saveScenePath, {});
        if (path.empty())
            path = s_currentSceneGuid ? GetCurrentScenePath() : GetLastSavedScenePath();

        const auto fail = [&](std::string_view reason)
        {
            Logger::Error("Could not save Scene '" + path + "': " + std::string(reason));
            return false;
        };
        const auto* registry = ECSSystem::GetRegistry();
        if (!registry)
            return fail("ComponentRegistry is unavailable");

        // 反映済みのWorldをChunk単位で読み、ルートと照会用のHandleを同時に集める
        const std::array required{ *registry->GetId<TransformHierarchy>() };
        std::vector<EntityHandle> roots;
        std::vector<EntityHandle> entities;
        for (const auto* archetype : ECSSystem::QueryArchetypes(required))
        {
            const auto column = archetype->FindColumn(required.front());
            for (size_t index = 0; index < archetype->GetChunkCount(); ++index)
            {
                const auto& chunk = archetype->GetChunk(index);
                const auto rows = chunk.GetEntities();
                for (size_t row = 0; row < rows.size(); ++row)
                {
                    const auto handle = rows[row].GetHandle();
                    entities.push_back(handle);
                    const auto* hierarchy = static_cast<const TransformHierarchy*>(chunk.GetElement(column, row));
                    if (!hierarchy->m_parent.IsValid())
                        roots.push_back(handle);
                }
            }
        }

        // Scene全体のScriptを一度照会し、各ルートの保存へ同じ結果を渡す
        auto scripts = ECSSystem::QueryScriptAttachments(entities, ScriptQueryMode::Overrides);
        if (!scripts)
            return fail("Script attachments are unavailable");

        // 現在値の差分を優先し、適用できなかった入力も次回の保存へ引き継ぐ
        std::erase_if(s_unappliedScripts, [](const auto& entry) { return !ECSSystem::GetEntity(entry.first); });
        for (const auto& [entity, unapplied] : s_unappliedScripts)
        {
            auto& savedScripts = (*scripts)[entity];
            for (const auto& entry : unapplied)
            {
                const auto& data = entry.m_data;
                const auto found = std::ranges::find(savedScripts, data.m_guid, &SerializedScript::m_guid);
                if (found == savedScripts.end())
                    savedScripts.push_back(data);
                else
                {
                    for (const auto& [name, value] : data.m_fields)
                        found->m_fields.try_emplace(name, value);
                }
            }
        }

        std::vector<SerializedEntity> snapshots;
        snapshots.reserve(roots.size());
        for (const auto root : roots)
        {
            auto snapshot = ECSSystem::SaveEntity(root, *scripts);
            if (!snapshot)
                return fail("Could not capture Entity hierarchy");
            snapshots.push_back(std::move(*snapshot));
        }

        // 永続化はAssetSystemに任せ、自動命名したパスも次の保存で選べるようにする
        auto saved = AssetSystem::Save(snapshots, path);
        if (!saved)
            return false;
        s_lastSavedSceneGuid = AssetSystem::GetActiveDatabase()->FindByPath(*saved)->m_guid;
        return true;
    }

    bool SceneSystem::CheckScene(const AssetDB& database, const GameRuntimeAPI& runtimeAPI, void* runtime,
        bool* reloaded, bool startScripts)
    {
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
        if (!info || info->m_type != AssetType::Scene || info->m_builtin)
            return fail("Scene path is not registered in the game Assets");
        const auto scene = EntityYamlReader::LoadScene(PathFromUtf8(database.SourcePath(*info)));
        if (!scene)
            return fail("Invalid Scene data");

        // 旧Scriptを終了する間は旧Entityを保持し、その後に全Entityを入れ替える
        if (!ECSSystem::ClearSceneEntities(runtime, runtimeAPI.ClearSceneScripts))
            return fail("Could not clear the previous Scene");
        s_unappliedScripts.clear();
        std::vector<SceneScriptAttachment> scripts;
        if (!ECSSystem::InstantiateScene(*scene, scripts))
            return fail("Could not instantiate Entities");

        // 他のEntityや親子関係が使える状態でScriptを生成する
        for (const auto& script : scripts)
        {
            const auto& data = *script.m_script;
            const auto result = runtimeAPI.AttachSceneScript(runtime, script.m_entity, data.m_guid);
            if (result == SceneScriptResult::UnknownType)
            {
                Logger::Error("Scene '" + path + "': Entity " + std::to_string(script.m_entity.m_index) +
                    " references unregistered Script " + AssetMetadata::FormatGuid(data.m_guid));
                s_unappliedScripts[script.m_entity].push_back({ data, true });
                continue;
            }
            if (result == SceneScriptResult::Failed)
                return fail("Could not attach Script " + AssetMetadata::FormatGuid(data.m_guid));

            // 追加予約中の実体へ名前で書き込み、開始後に上書きすることを防ぐ
            SerializedScript unapplied{ data.m_guid };
            for (const auto& [name, value] : data.m_fields)
            {
                if (runtimeAPI.WriteScriptField(runtime, script.m_entity, data.m_guid, name, value))
                    continue;

                Logger::Warning("Scene '" + path + "': Entity " + std::to_string(script.m_entity.m_index) +
                    " could not restore Script field '" + name + "' (" + AssetMetadata::FormatGuid(data.m_guid) + ")");
                unapplied.m_fields.emplace(name, value);
            }
            if (!unapplied.m_fields.empty())
                s_unappliedScripts[script.m_entity].push_back({ std::move(unapplied), false });
        }
        if (!runtimeAPI.FlushScripts(runtime, startScripts))
            return fail("Could not commit Script attachments");

        s_currentSceneGuid = info->m_guid;
        if (reloaded != nullptr)
            *reloaded = true;
        return true;
    }

#if HESTIA_EDITOR
    std::vector<AssetGuid> SceneSystem::GetMissingScriptGuids(EntityHandle entity)
    {
        std::vector<AssetGuid> guids;
        const auto found = s_unappliedScripts.find(entity);
        if (found != s_unappliedScripts.end())
        {
            for (const auto& entry : found->second)
            {
                if (entry.m_missing)
                    guids.push_back(entry.m_data.m_guid);
            }
        }
        return guids;
    }
#endif
}
