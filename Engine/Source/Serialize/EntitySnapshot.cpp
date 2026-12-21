/*=============================================================================

 File   : EntitySnapshot.cpp
 Desc   : Entity 階層の保存データを ECS の公開操作で取得・構築し、Prefab を展開する。

------------------------------------------------------------------------------

 Date   : 2026/12/20
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Serialize/EntitySnapshot.h"

#include <algorithm>
#include <string>

#include "API/ScriptFieldValue.h"
#include "Asset/AssetSystem.h"
#include "ECS/Component.h"
#include "ECS/ECSSystem.h"
#include "ECSComponents/Transform/TransformData.h"
#include "ECSProcess/Transform/EntityHierarchy.h"
#include "ECSProcess/Transform/TransformProcess.h"
#include "Log/Logger.h"

namespace Hestia
{
    namespace
    {
        // 取得済みの Script の保存データを、同じ Handle のノードへ写す
        void SaveScripts(SerializedEntity& entity, const SerializedScriptsByEntity& scripts)
        {
            const auto found = scripts.find(entity.source);
            if (found != scripts.end())
                entity.scripts = found->second;
        }
    }

    std::optional<SerializedEntity> EntitySnapshot::CaptureEntity(EntityHandle handle)
    {
        const auto* slot = ECSSystem::GetLiveEntitySlot(handle);
        if (slot == nullptr)
            return std::nullopt;

        // 列を持たないTagも保存構成に含める
        const auto& registry = *ECSSystem::GetRegistry();
        SerializedEntity result{ handle, {} };
        result.active = ECSSystem::IsActive(handle);
        const auto& types = slot->archetype->GetSignature().types;
        result.components.reserve(types.size());
        for (const auto type : types)
        {
            const ComponentInfo& info = *registry.GetInfo(type);
            auto& component = result.components.emplace_back(info.name);
            if (info.size == 0)
                continue;

            component.fields.reserve(info.serializeFields.size());
            const void* source = slot->chunk->GetElement(slot->archetype->FindColumn(type), slot->row);
            for (const auto& field : info.serializeFields)
                component.fields.emplace(field.name, field.read(source, handle));
        }
        return result;
    }

    std::optional<SerializedEntity> EntitySnapshot::Capture(EntityHandle root, const SerializedScriptsByEntity& scripts)
    {
        // Worldの親子関係を、独立した保存用のツリーへ移す
        const auto capture = [&](this const auto& self, EntityHandle handle) -> std::optional<SerializedEntity>
        {
            auto snapshot = CaptureEntity(handle);
            if (!snapshot)
            {
                Logger::Error("Could not serialize Entity " + std::to_string(handle.index));
                return std::nullopt;
            }

            SaveScripts(*snapshot, scripts);
            const auto children = EntityHierarchy::GetChildren(handle);
            snapshot->children.reserve(children.size());
            for (const auto child : children)
            {
                if (!ECSSystem::IsLive(child))
                    continue;

                auto childSnapshot = self(child);
                if (!childSnapshot)
                    return std::nullopt;
                snapshot->children.push_back(std::move(*childSnapshot));
            }
            return snapshot;
        };
        return capture(root);
    }

    void EntitySnapshot::BindScriptAttachmentQuery(void* runtime, ScriptAttachmentQuery query) noexcept
    {
        s_scriptRuntime = runtime;
        s_scriptQuery = query;
    }

    std::optional<SerializedScriptsByEntity> EntitySnapshot::QueryScriptAttachments(std::span<const EntityHandle> entities,
        ScriptQueryMode mode)
    {
        SerializedScriptsByEntity scripts;
        if (s_scriptQuery == nullptr)
            return scripts;

        // visitor が借用する名前と値を、Engine 所有の保存データへコピーする
        const auto collect = [](void* context, EntityHandle entity, AssetGuid guid, std::string_view,
            const ScriptFieldValue* fields, std::size_t count)
        {
            auto& script = (*static_cast<SerializedScriptsByEntity*>(context))[entity].emplace_back(guid);
            for (std::size_t index = 0; index < count; ++index)
                script.fields.emplace(fields[index].name, fields[index].value);
        };
        if (!s_scriptQuery(s_scriptRuntime, entities.data(), entities.size(), mode, &scripts, collect))
            return std::nullopt;
        return scripts;
    }

    bool EntitySnapshot::Validate(std::span<const SerializedEntity> roots)
    {
        // 展開と同じ規則で、名前の解決と値の変換可否だけを先に確かめる
        const auto& registry = *ECSSystem::GetRegistry();
        const auto validate = [&](this const auto& self, const SerializedEntity& entity) -> bool
        {
            for (const auto& component : entity.components)
            {
                const auto* info = registry.FindInfo(component.typeName);
                if (info == nullptr)
                {
                    Logger::Error("Unknown serialized Component: " + component.typeName);
                    return false;
                }

                // Tag は保存フィールドを持たないため、値があれば未登録のフィールドとして扱う
                for (const auto& [name, value] : component.fields)
                {
                    const auto field = std::ranges::find(info->serializeFields, name, &SerializeFieldDescriptor::name);
                    if (field == info->serializeFields.end() || !field->accepts(value))
                    {
                        Logger::Error("Invalid serialized field: " + component.typeName + "." + name);
                        return false;
                    }
                }
            }
            for (const auto& child : entity.children)
            {
                if (!self(child))
                    return false;
            }
            return true;
        };

        for (const auto& root : roots)
        {
            if (!validate(root))
                return false;
        }
        return true;
    }

    bool EntitySnapshot::Instantiate(std::span<const SerializedEntity> roots, std::vector<SceneScriptAttachment>& scripts,
        std::span<const EntityHandle> parents, InstantiatedEntityHierarchies* result)
    {
        // 即時に生成できる状態で、親の指定がルートと対応している場合だけ展開する
        if (ECSSystem::IsStructureLocked() || (!parents.empty() && parents.size() != roots.size()))
            return false;
        for (const auto parent : parents)
        {
            if (parent.IsValid() && !ECSSystem::IsLive(parent))
                return false;
        }

        // 全 Entity を先に展開し、Script の生成は呼び出し元へ返す
        InstantiatedEntityHierarchies created;
        const auto firstScript = scripts.size();
        for (std::size_t index = 0; index < roots.size(); ++index)
        {
            const EntityHandle parent = parents.empty() ? EntityHandle{} : parents[index];
            const auto root = InstantiateNode(roots[index], parent, nullptr, nullptr, nullptr, &scripts,
                result ? &created.entities : nullptr);
            if (root.IsValid())
            {
                created.roots.push_back(root);
                if (NormalizeStaticHierarchy(root))
                    continue;
            }

            // InstantiateNodeが失敗したルートは破棄予約済み。構築済みのルートとScript対応を戻す
            for (const auto completed : created.roots)
                ECSSystem::DestroyEntity(completed);
            scripts.resize(firstScript);
            return false;
        }
        if (result)
            *result = std::move(created);
        return true;
    }

    EntityHandle EntitySnapshot::Instantiate(const Prefab& prefab)
    {
        return InstantiatePrefab(prefab, nullptr, nullptr, nullptr);
    }

    EntityHandle EntitySnapshot::Instantiate(AssetHandle<Prefab> handle)
    {
        const auto* prefab = AssetSystem::Get(handle);
        return prefab ? Instantiate(*prefab) : EntityHandle{};
    }

    EntityHandle EntitySnapshot::Instantiate(const Prefab& prefab,
        const Vector3& position, const Quaternion& rotation, const Vector3& scale)
    {
        return InstantiatePrefab(prefab, &position, &rotation, &scale);
    }

    EntityHandle EntitySnapshot::Instantiate(AssetHandle<Prefab> handle,
        const Vector3& position, const Quaternion& rotation, const Vector3& scale)
    {
        const auto* prefab = AssetSystem::Get(handle);
        return prefab ? Instantiate(*prefab, position, rotation, scale) : EntityHandle{};
    }

    EntityHandle EntitySnapshot::InstantiatePrefab(const Prefab& prefab,
        const Vector3* position, const Quaternion* rotation, const Vector3* scale)
    {
        if (ECSSystem::IsStructureLocked())
        {
            Logger::Error("Prefab instantiation requires immediate Entity creation");
            return {};
        }

        const auto root = InstantiateNode(prefab.root, {}, position, rotation, scale);
        if (root.IsValid() && NormalizeStaticHierarchy(root))
            return root;

        if (root.IsValid())
            ECSSystem::DestroyEntity(root);
        Logger::Error("Could not instantiate Prefab: " + prefab.name);
        return {};
    }

    EntityHandle EntitySnapshot::InstantiateNode(const SerializedEntity& source, EntityHandle parent,
        const Vector3* position, const Quaternion* rotation, const Vector3* scale,
        std::vector<SceneScriptAttachment>* sceneScripts, std::vector<EntityHandle>* entities)
    {
        // 保存した構成のArchetypeへ直接生成する
        const auto& registry = *ECSSystem::GetRegistry();
        std::vector<ComponentTypeId> types;
        std::vector<const ComponentInfo*> infos;
        for (const auto& component : source.components)
        {
            const auto* info = registry.FindInfo(component.typeName);
            if (info == nullptr)
            {
                Logger::Error("Unknown serialized Component: " + component.typeName);
                return {};
            }
            types.push_back(info->id);
            infos.push_back(info);
        }

        // Entityを生成
        const auto handle = ECSSystem::CreateEntity(types);
        if (!handle.IsValid())
            return {};

        // 保存済みリンクとLocal設定を復元する。3DのWorldは新しい親で再計算する
        if (parent.IsValid())
        {
            // 保存されたStatic構成は階層の全リンクを構築してから正規化する
            if (!EntityHierarchy::PrepareParentChange(handle, parent))
                return FailNode(handle, "could not attach child");
            EntityHierarchy::LinkParent(handle, parent);
            if (auto* transform = ECSSystem::GetComponent<Transform>(handle))
                transform->state = TransformState::Dirty;
        }

        // コンポーネントのフィールドを保存値で上書きする
        const auto* slot = ECSSystem::GetLiveEntitySlot(handle);
        for (size_t index = 0; index < infos.size(); ++index)
        {
            const auto& info = *infos[index];
            const auto& fields = source.components[index].fields;
            if (info.size == 0)
            {
                if (!fields.empty())
                    return FailNode(handle, "unregistered fields in " + info.name);
                continue;
            }

            const auto column = slot->archetype->FindColumn(info.id);
            auto* destination = slot->chunk->GetElement(column, slot->row);

            size_t applied = 0;
            for (const auto& field : info.serializeFields)
            {
                const auto value = fields.find(std::string(field.name));
                if (value == fields.end())
                    continue;

                // Setterの呼出
                if (!field.write(destination, handle, value->second))
                    return FailNode(handle, "could not apply " + info.name + "." + value->first);

                ++applied;
            }
            if (applied != fields.size())
                return FailNode(handle, "unregistered fields in " + info.name);
        }

        // PrefabのルートにLocal TRSが保存されていれば、Transformを上書きする
        if (position)
        {
            auto* transform = ECSSystem::GetComponent<Transform>(handle);
            if (transform == nullptr || !TransformProcess::SetLocalTRS(handle, *transform,
                *ECSSystem::GetComponent<TransformHierarchy>(handle), *position, *rotation, *scale))
                return FailNode(handle, "invalid root Local TRS");
        }

        // 保存したStaticは生成時からStaticTagを持ち、Runで走査されない。保存値がなくDirtyのまま残る行もここで確定する
        TransformProcess::SettleStatic(handle);

        // SceneのActiveを適用してから、後で追加するScriptの対応を記録する
        if (sceneScripts)
        {
            if (!ECSSystem::SetActive(handle, source.active))
                return FailNode(handle, "could not restore Entity Active state");
            for (const auto& script : source.scripts)
                sceneScripts->push_back({ handle, &script });
        }

        // 保存データと同じ順で Handle を返し、再展開後の対応付けに使う
        if (entities)
            entities->push_back(handle);
        for (const auto& child : source.children)
        {
            if (!InstantiateNode(child, handle, nullptr, nullptr, nullptr, sceneScripts, entities).IsValid())
            {
                ECSSystem::DestroyEntity(handle);
                return {};
            }
        }
        return handle;
    }


    EntityHandle EntitySnapshot::FailNode(EntityHandle handle, std::string_view reason)
    {
        Logger::Error(reason);
        // 接続済みの子孫も破棄予約する
        ECSSystem::DestroyEntity(handle);
        return {};
    }

    bool EntitySnapshot::NormalizeStaticHierarchy(EntityHandle root)
    {
        // 親から順に確認し、Dynamicな祖先の下に残ったStaticTagを取り除く。保存データの展開は StaticTag を直接付け外してよい経路
        for (const auto entity : EntityHierarchy::GetAllHierarchy(root))
        {
            const auto parent = EntityHierarchy::GetParent(entity);
            if (parent.IsValid() && !ECSSystem::HasComponent<StaticTag>(parent) &&
                ECSSystem::HasComponent<StaticTag>(entity) && !ECSSystem::RemoveComponent<StaticTag>(entity))
                return false;
        }
        return true;
    }
}