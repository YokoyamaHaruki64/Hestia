/*=============================================================================

 File   : GameRuntime.cpp
 Desc   : Engine からの GameRuntime 呼び出しと Script の寿命を管理する。

------------------------------------------------------------------------------

 Date   : 2026/11/13
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Runtime/GameRuntime.h"

#include <new>

#include "GameCore/Include/Facade/GameAssets.h"
#include "GameCore/Include/Facade/GameInput.h"
#include "GameCore/Include/Facade/GameScene.h"
#include "GameCore/Include/Facade/GameTime.h"
#include "Runtime/World.h"

namespace HestiaGame::Detail
{
    namespace
    {
        // Facade と Runtime が使う Engine のテーブルと関数がすべて揃っているか確かめる
        bool IsComplete(const Hestia::GameEngineAPI& api) noexcept
        {
            const auto set = [](auto... pointers) { return ((pointers != nullptr) && ...); };
            if (!set(api.time, api.entity, api.ecsProcess, api.log, api.asset, api.scene, api.input))
                return false;

            const auto& entity = *api.entity;
            const auto& input = *api.input;
            const auto& asset = *api.asset;
            const auto operations = [&]<class... Types>(Hestia::TypeList<Types...>)
            {
                return (set(asset.GetOperations<Types>().Load, asset.GetOperations<Types>().Get,
                    asset.GetOperations<Types>().LoadByReference, asset.GetOperations<Types>().GetGuid) && ...);
            };
            return set(api.time->data, api.time->SetTimeScale) &&
                set(entity.CreateEntity, entity.DestroyEntity, entity.Exists, entity.IsActive, entity.SetActive,
                    entity.SetName, entity.SetTag, entity.FindFirstEntityByName, entity.FindEntitiesByTag,
                    entity.AddProcess, entity.FindEntitiesWithProcess, entity.ClearEntitySearchResults,
                    entity.TryGetPendingDestroy, entity.SetActiveChangedCallback, entity.Instantiate) &&
                set(api.log->Log, api.log->Warning, api.log->Error) &&
                set(api.scene->GetCurrentSceneName, api.scene->GetCurrentScenePath, api.scene->LoadScene) &&
                set(input.KeyHold, input.KeyDown, input.KeyRelease, input.MouseHold, input.MouseDown, input.MouseRelease,
                    input.MousePosition, input.DeltaPosition, input.DeltaScroll, input.SetCursorLockMode,
                    input.GetCursorLockMode, input.SetCursorVisible, input.GetCursorVisible) &&
                operations(Hestia::AssetTypeList{}) &&
                set(asset.materialOperations.GetProperty, asset.materialOperations.SetProperty,
                    asset.materialOperations.GetShader, asset.materialOperations.SetShader);
        }
    }

    GameRuntime* GameRuntime::Create(const Hestia::GameEngineAPI* api, bool (*registerScripts)())
    {
        // 公開境界で必須のテーブルと関数を一度だけ確かめ、以降はテーブルの有効性を前提とする
        if (World::s_runtime != nullptr || api == nullptr || !IsComplete(*api))
            return nullptr;
        const auto& entity = *api->entity;
        // 生成に失敗した Runtime は unique_ptr の破棄で Finalize される
        std::unique_ptr<GameRuntime> runtime(new (std::nothrow) GameRuntime(*api));
        if (!runtime)
            return nullptr;

        // Facade の接続先を Runtime が借用する Engine のテーブルにする
        World::s_runtime = runtime.get();
        EngineConnection::s_api = api;

        // 初期配置のコールバックから Active を変更する場合も ECS から通知を受ける
        entity.SetActiveChangedCallback(runtime.get(), [](void* context, Hestia::EntityHandle handle, bool active)
        {
            static_cast<GameRuntime*>(context)->OnEntityActiveChanged(handle, active);
        });

        // 型一覧を確定させてから、Script の配置とコールバックを許可する
        runtime->m_initializing = true;
        const bool registered = registerScripts == nullptr || registerScripts();
        runtime->m_initializing = false;
        runtime->m_initialized = registered;
        if (!registered)
            return nullptr;

        // 型登録中に保留された変更を、最初の FixedUpdate より前に反映する
        runtime->EndFrame();
        return runtime.release();
    }

    void GameRuntime::Finalize()
    {
        // OnDestroy が既存の Facade を利用できる状態で Script の実体を先に解放する
        m_initialized = false;
        m_engineAPI.entity->SetActiveChangedCallback(nullptr, nullptr);
        for (auto& storage : m_storages)
            storage->DestroyAll();

        // 索引と Storage を破棄してから Facade の接続を解除する
        m_storageIndices.clear();
        m_guidStorageIndices.clear();
        m_storageGuids.clear();
        m_entityScripts.clear();
        m_storages.clear();
        EngineConnection::s_api = nullptr;
        World::s_runtime = nullptr;
    }

    void GameRuntime::Run(ScriptPhase phase)
    {
        if (!m_initialized)
            return;
        for (auto& storage : m_storages)
            storage->Run(phase);
    }

    void GameRuntime::EndFrame()
    {
        if (!m_initialized)
            return;

        // 破棄通知が完了してから、次のフレームに向けた追加を反映する
        // OnDestroy 中にも破棄予約が増えるため、Handle を一件ずつ現在の列から読む
        Hestia::EntityHandle entity;
        for (std::size_t index = 0; m_engineAPI.entity->TryGetPendingDestroy(index, &entity); ++index)
        {
            for (auto& storage : m_storages)
                storage->Remove(entity);
        }

        CommitAttachments();
    }

    bool GameRuntime::FlushScripts(bool startScripts)
    {
        m_startScripts = startScripts;
        CommitAttachments();
        if (!startScripts)
            return true;

        // 全 Script の実体と索引を確定してから開始する。OnStart で増えた動的追加も反映する
        for (auto& storage : m_storages)
            storage->StartSceneScripts();
        CommitAttachments();
        return true;
    }

    void GameRuntime::CommitAttachments()
    {
        // フレーム境界でStorageの反映と逆引き索引を同期する
        for (std::size_t index = 0; index < m_storages.size(); ++index)
            m_storages[index]->Flush(m_entityScripts, index);
    }

    void GameRuntime::ClearSceneScripts()
    {
        // OnDestroyから旧SceneのScriptが追加されないよう、操作を一時的に閉じる
        m_initialized = false;
        for (auto& storage : m_storages)
            storage->DestroyAll();
        m_entityScripts.clear();
        m_startScripts = false;
        m_initialized = true;
    }

    bool GameRuntime::QueryAttachedScripts(const Hestia::EntityHandle* entities, std::size_t count,
        Hestia::ScriptQueryMode mode, void* context, Hestia::ScriptAttachmentVisitor visitor) const
    {
        if (!m_initialized || !visitor || (!entities && count != 0))
            return false;

        // 保存時の既定値は照会の間だけ型ごとに共有する
        std::unordered_map<std::size_t, std::vector<Hestia::ScriptFieldValue>> defaultsByStorage;
        for (std::size_t index = 0; index < count; ++index)
        {
            const auto entity = entities[index];
            const auto found = m_entityScripts.find(entity);
            if (found == m_entityScripts.end())
                continue;

            for (const auto storageIndex : found->second)
            {
                // AttachmentsOnly 以外では保存フィールドの現在値を読む
                auto& storage = *m_storages[storageIndex];
                std::vector<Hestia::ScriptFieldValue> fields;
                if (mode != Hestia::ScriptQueryMode::AttachmentsOnly && storage.HasFields())
                {
                    if (const auto* instance = storage.FindInstance(entity))
                        fields = storage.ReadFields(instance);
                }

                // Overrides では型の既定値と異なるフィールドだけを前詰めで残す
                // ReadFields と ReadDefaultFields は同じ型の生成関数から得るため、添字でフィールドが対応する
                if (mode == Hestia::ScriptQueryMode::Overrides && !fields.empty())
                {
                    auto [entry, inserted] = defaultsByStorage.try_emplace(storageIndex);
                    if (inserted)
                        entry->second = storage.ReadDefaultFields();

                    const auto& defaults = entry->second;
                    std::size_t overrideCount = 0;
                    for (std::size_t fieldIndex = 0; fieldIndex < fields.size(); ++fieldIndex)
                    {
                        if (fields[fieldIndex].value == defaults[fieldIndex].value)
                            continue;
                        if (overrideCount != fieldIndex)
                            fields[overrideCount] = std::move(fields[fieldIndex]);
                        ++overrideCount;
                    }
                    fields.resize(overrideCount);
                }

                visitor(context, entity, m_storageGuids[storageIndex], storage.GetClassName(),
                    fields.data(), fields.size());
            }
        }
        return true;
    }

    bool GameRuntime::ReadScriptField(Hestia::EntityHandle entity, Hestia::AssetGuid guid,
        std::string_view name, void* context, Hestia::ScriptFieldVisitor visitor) const
    {
        const auto found = m_guidStorageIndices.find(guid);
        if (!m_initialized || !visitor || found == m_guidStorageIndices.end())
            return false;

        auto& storage = *m_storages[found->second];
        const auto field = storage.ReadField(storage.FindInstance(entity), name);
        if (!field)
            return false;

        visitor(context, *field);
        return true;
    }

    bool GameRuntime::WriteScriptField(Hestia::EntityHandle entity, Hestia::AssetGuid guid,
        std::string_view name, const Hestia::SerializedValue& value)
    {
        const auto found = m_guidStorageIndices.find(guid);
        if (!m_initialized || found == m_guidStorageIndices.end())
            return false;

        auto& storage = *m_storages[found->second];
        return storage.WriteField(storage.FindInstance(entity), name, value);
    }

    Hestia::SceneScriptResult GameRuntime::AttachSceneScript(Hestia::EntityHandle entity, Hestia::AssetGuid guid)
    {
        using Hestia::SceneScriptResult;
        if (!m_initialized || !m_engineAPI.entity->Exists(entity))
            return SceneScriptResult::Failed;

        const auto found = m_guidStorageIndices.find(guid);
        if (found == m_guidStorageIndices.end())
            return SceneScriptResult::UnknownType;

        // Script のコンストラクターの例外は Script の不具合として記録し、その Script だけを付けずに続ける
        try
        {
            return m_storages[found->second]->AddDefault(entity, ++m_lastAttachment) ?
                SceneScriptResult::Attached : SceneScriptResult::Failed;
        }
        catch (...)
        {
            Logger::Error("GameRuntime failed to construct a Scene Script");
            return SceneScriptResult::Failed;
        }
    }

    void GameRuntime::QueryRegisteredScripts(void* context, Hestia::RegisteredScriptVisitor visitor) const
    {
        if (!m_initialized || !visitor)
            return;

        // 型を追加した順に、選択に必要な GUID と名前だけを返す
        for (std::size_t index = 0; index < m_storages.size(); ++index)
            visitor(context, m_storageGuids[index], m_storages[index]->GetClassName());
    }

    bool GameRuntime::DetachSceneScript(Hestia::EntityHandle entity, Hestia::AssetGuid guid)
    {
        // 型登録の逆引きから既存の個別削除を使う
        const auto found = m_guidStorageIndices.find(guid);
        return m_initialized && found != m_guidStorageIndices.end() && m_storages[found->second]->Remove(entity);
    }

    void GameRuntime::OnEntityActiveChanged(Hestia::EntityHandle entity, bool active)
    {
        if (!m_initialized)
            return;

        // 通知中の再変更は、先行する変更を全 Script へ届けてから処理する
        const bool isNotifying = !m_activeChanges.empty();
        m_activeChanges.push_back({ entity, active, m_lastAttachment });
        if (isNotifying)
            return;

        // 配信中に追加された変更も順に届けるため、伸びる配列を添字で走査する
        for (std::size_t index = 0; index < m_activeChanges.size(); ++index)
        {
            const auto change = m_activeChanges[index];
            for (auto& storage : m_storages)
                storage->NotifyActive(change.entity, change.active, change.lastAttachment);
        }
        m_activeChanges.clear();
    }

}
