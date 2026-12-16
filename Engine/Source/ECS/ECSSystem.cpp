/*=============================================================================

 File   : ECSSystem.cpp
 Desc   : Engine内のECS初期化とWorld操作のstatic入口を実装する。

------------------------------------------------------------------------------

 Date   : 2026/10/16
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "ECS/ECSSystem.h"

#include <algorithm>
#include <array>
#include <unordered_set>

#include "API/ECSProcess/TransformAPI.h"
#include "Engine/Include/API/ScriptFieldValue.h"
#include "Asset/AssetSystem.h"
#include "ECS/Component.h"
#include "Graphics/Camera.h"
#include "Graphics/DirectionalLight.h"
#include "Graphics/MeshRenderer.h"
#include "Log/Logger.h"
#include "Transform/TransformData.h"
#include "Transform/TransformProcess.h"
#include "UI/UIData.h"
#include "UI/UIProcess.h"
#include "Transform/EntityHierarchy.h"

namespace Hestia
{
    namespace
    {
        void SaveScripts(SerializedEntity& entity, const SerializedScriptsByEntity& scripts)
        {
            const auto found = scripts.find(entity.m_source);
            if (found != scripts.end())
                entity.m_scripts = found->second;
        }
    }

    ECSSystem* ECSSystem::s_instance = nullptr;

    ECSSystem::ECSSystem()
        : m_world(m_registry)
    {
    }

    ECSSystem::~ECSSystem()
    {
        Finalize();
    }

    bool ECSSystem::Initialize(const ECSSettings& settings)
    {
        // WorldのChunk容量の設定
        if (m_isInitialized || m_isInitializing || s_instance != nullptr ||
            !m_world.ConfigureChunkSize(settings.m_chunkByteSize))
        {
            Logger::Error("ECSSystem::Initialize is unavailable in the current ECS state");
            return false;
        }

        // RegisterECS中だけProcess登録を許可し、必須Component登録後にWorldを有効化する
        s_instance = this;
        m_isInitializing = true;
        m_world.m_acceptsProcessRegistration = true;
        m_processAPI = CreateECSProcessAPI();
        bool registrationSucceeded = false;

        registrationSucceeded = RegisterECS();

        if (!registrationSucceeded)
        {
            Logger::Error("ECSSystem::Initialize failed to register Components");
            Finalize();
            return false;
        }

        m_world.m_acceptsProcessRegistration = false;

        // 登録済みの必須型を渡し、Worldには型IDで構成を管理させる
        const std::array requiredTypes{
            *m_registry.GetId<Name>(), *m_registry.GetId<Tag>(), *m_registry.GetId<Layer>(),
            *m_registry.GetId<TransformHierarchy>()
        };
        m_world.m_spatialTypes = ECSWorld::SpatialComponentTypes{
            *m_registry.GetId<Transform>(), *m_registry.GetId<UITransform>(), *m_registry.GetId<TransformCache>() };
        if (!m_world.Initialize(requiredTypes))
        {
            Logger::Error("ECSSystem::Initialize failed to initialize ECSWorld");
            Finalize();
            return false;
        }


        m_isInitializing = false;
        m_isInitialized = true;
        return true;
    }

    bool ECSSystem::RegisterECS()
    {
        // 簡略化用マクロとusing宣言
        using enum ECSProcessPhase;

#define REGISTER_COMPONENT(Type, TypeName) \
    if (!RegisterComponent<Type>(TypeName).has_value()) { \
        Logger::Error("ECS: Failed to Component Register: " #Type); \
        return false; \
    }

#define REGISTER_PROCESS(Type, Phase, Name) \
    if (!RegisterProcess<Type>(Phase, Name)) { \
        Logger::Error("ECS: Failed to Process Register: " #Type); \
        return false; \
    }

#define REGISTER_GAME_PROCESS(API, Type, Phase, Name) \
    if (!RegisterGameProcess<API, Type>(Phase, Name)) { \
        Logger::Error("ECS: Failed to Game Process Register: " #Type); \
        return false; \
    }

        // Component登録
        REGISTER_COMPONENT(Name, "Hestia::Name");
        REGISTER_COMPONENT(Tag, "Hestia::Tag");
        REGISTER_COMPONENT(StaticTag, "Hestia::StaticTag");
        REGISTER_COMPONENT(Layer, "Hestia::Layer");
        REGISTER_COMPONENT(Transform, "Hestia::Transform");
        REGISTER_COMPONENT(TransformCache, "Hestia::TransformCache");
        REGISTER_COMPONENT(TransformHierarchy, "Hestia::TransformHierarchy");
        REGISTER_COMPONENT(CameraComponent, "Hestia::CameraComponent");
        REGISTER_COMPONENT(DirectionalLight, "Hestia::DirectionalLight");
        REGISTER_COMPONENT(MeshRenderer, "Hestia::MeshRenderer");
        REGISTER_COMPONENT(Canvas, "Hestia::Canvas");
        REGISTER_COMPONENT(UITransform, "Hestia::UITransform");
        REGISTER_COMPONENT(UIImage, "Hestia::UIImage");

        // World 行列を確定し、視点を更新してから描画を収集する
        REGISTER_GAME_PROCESS(TransformAPI, TransformProcess, PreRender, "Transform");
        REGISTER_PROCESS(CameraProcess, PreRender, "Camera");
        REGISTER_PROCESS(DirectionalLightProcess, PreRender, "Directional Light");
        REGISTER_GAME_PROCESS(MeshRendererAPI, MeshRendererProcess, PreRender, "Mesh Renderer");

        // Canvas と UI 行列を画像の提出前に確定する
        REGISTER_PROCESS(CanvasProcess, PreRender, "Canvas");
        REGISTER_PROCESS(UITransformProcess, PreRender, "UI Transform");
        REGISTER_PROCESS(UIImageProcess, PreRender, "UI Image");

        // マクロ解除
#undef REGISTER_COMPONENT
#undef REGISTER_PROCESS
#undef REGISTER_GAME_PROCESS

        return true;
    }

    void ECSSystem::Finalize()
    {
        if (m_world.m_isRunningProcess || m_world.m_isApplyingChanges ||
            m_world.m_isEndingFrame)
        {
            Logger::Error("ECSSystem::Finalize is unavailable in the current ECS state");
            return;
        }

        m_isInitializing = false;
        m_isInitialized = false;
        m_processAPI = {};
#if HESTIA_EDITOR || HESTIA_TEST
        m_editorProcesses.clear();
#endif
        // ArchetypeのLayoutがRegistry情報を参照するためWorldを先に解放する
        m_world.Finalize();
        m_registry.Finalize();

        if (s_instance == this)
            s_instance = nullptr;
    }

    void ECSSystem::SetEntityActiveChangedCallback(void* context,
        void (*callback)(void*, EntityHandle, bool)) noexcept
    {
        if (s_instance == nullptr)
            return;

        s_instance->m_world.m_entityActiveChangedContext = context;
        s_instance->m_world.m_entityActiveChanged = callback;
    }

    void ECSSystem::SetStaticEntityChangedCallback(void* context, void (*callback)(void*, EntityHandle)) noexcept
    {
        if (s_instance)
            s_instance->m_world.SetStaticEntityChangedCallback(context, callback);
    }

    EntityHandle ECSSystem::CreateEntity()
    {
        if (s_instance == nullptr)
        {
            Logger::Error("ECSSystem::CreateEntity called while ECS is unavailable");
            return {};
        }

        return CreateEntity<Transform, TransformCache>();
    }

    EntityHandle ECSSystem::CreateEntity(std::span<const ComponentTypeId> componentTypes)
    {
        if (s_instance == nullptr)
        {
            Logger::Error("ECSSystem::CreateEntity called while ECS is unavailable");
            return {};
        }

        return s_instance->m_world.CreateEntity(componentTypes);
    }

    EntityHandle ECSSystem::CreateCanvas()
    {
        return CreateEntity<Canvas, UITransform, TransformCache>();
    }

    EntityHandle ECSSystem::CreateUI(EntityHandle parent)
    {
        return CreateUI(parent, false);
    }

    EntityHandle ECSSystem::CreateUIImage(EntityHandle parent)
    {
        return CreateUI(parent, true);
    }

    EntityHandle ECSSystem::CreateUI(EntityHandle parent, bool withImage)
    {
        // 親子リンクまで同じ操作内で確定するため、生存中のUI親と即時生成を要求する
        const auto* parentEntity = GetEntity(parent);
        if (parentEntity == nullptr || parentEntity->IsDestroy() || GetComponent<UITransform>(parent) == nullptr ||
            s_instance->m_world.m_isRunningProcess)
            return {};

        const auto entity = withImage ? CreateEntity<UITransform, TransformCache, UIImage>() :
            CreateEntity<UITransform, TransformCache>();
        if (!entity.IsValid() || UITransformProcess::SetParent(entity, parent))
            return entity;

        DestroyEntity(entity);
        return {};
    }

    void ECSSystem::DestroyEntity(EntityHandle handle)
    {
        if (s_instance == nullptr)
        {
            Logger::Error("ECSSystem::DestroyEntity called while ECS is unavailable");
            return;
        }

        // 生存中の子孫はTransformから取得し、生成待ちの取消しも含めてWorldに任せる
        const auto hierarchy = TransformProcess::GetAllHierarchy(handle);
        const auto additional = std::span{ hierarchy }.subspan(hierarchy.empty() ? 0 : 1);
        s_instance->m_world.DestroyEntity(handle, additional);
    }

    Entity* ECSSystem::GetEntity(EntityHandle handle) noexcept
    {
        if (s_instance == nullptr)
        {
            Logger::Error("ECSSystem::GetEntity called while ECS is unavailable");
            return nullptr;
        }
        return s_instance->m_world.GetEntity(handle);
    }

    std::optional<SerializedEntity> ECSSystem::SerializeEntity(EntityHandle handle)
    {
        // HandleベースのフィールドGetterと同じWorldから取得する
        if (s_instance == nullptr || !s_instance->m_isInitialized)
            return std::nullopt;

        return s_instance->m_world.SerializeEntity(handle);
    }

    std::optional<SerializedEntity> ECSSystem::SaveEntity(EntityHandle root)
    {
        auto snapshot = SaveEntity(root, {});
        if (!snapshot || !s_instance->m_scriptQuery)
            return snapshot;

        // 保存できた全ノードのHandleだけを一度にGameRuntimeへ渡す
        std::vector<EntityHandle> handles;
        std::vector<SerializedEntity*> nodes;
        const auto collect = [&](this const auto& self, SerializedEntity& node) -> void
        {
            handles.push_back(node.m_source);
            nodes.push_back(&node);
            for (auto& child : node.m_children)
                self(child);
        };
        collect(*snapshot);

        const auto scripts = QueryScriptAttachments(handles);
        if (!scripts)
        {
            Logger::Error("Could not query Script attachments for Entity " + std::to_string(root.m_index));
            return std::nullopt;
        }
        for (auto* node : nodes)
            SaveScripts(*node, *scripts);
        return snapshot;
    }

    std::optional<SerializedEntity> ECSSystem::SaveEntity(EntityHandle root, const SerializedScriptsByEntity& scripts)
    {
        if (s_instance == nullptr || !s_instance->m_isInitialized)
        {
            Logger::Error("ECSSystem::SaveEntity requires an initialized ECS");
            return std::nullopt;
        }

        auto& world = s_instance->m_world;
        // Worldの親子関係を、独立した保存用のツリーへ移す
        const auto capture = [&](this const auto& self, EntityHandle handle) -> std::optional<SerializedEntity>
        {
            auto snapshot = world.SerializeEntity(handle);
            if (!snapshot)
            {
                Logger::Error("Could not serialize Entity " + std::to_string(handle.m_index));
                return std::nullopt;
            }

            SaveScripts(*snapshot, scripts);
            const auto children = TransformProcess::GetChildren(handle);
            snapshot->m_children.reserve(children.size());
            for (const auto child : children)
            {
                const auto* entity = world.GetEntity(child);
                if (entity != nullptr && entity->IsDestroy())
                    continue;

                auto childSnapshot = self(child);
                if (!childSnapshot)
                    return std::nullopt;
                snapshot->m_children.push_back(std::move(*childSnapshot));
            }
            return snapshot;
        };
        return capture(root);
    }

    void ECSSystem::BindScriptAttachmentQuery(void* runtime, ScriptAttachmentQuery query) noexcept
    {
        if (s_instance)
        {
            s_instance->m_scriptRuntime = runtime;
            s_instance->m_scriptQuery = query;
        }
    }

    std::optional<SerializedScriptsByEntity> ECSSystem::QueryScriptAttachments(std::span<const EntityHandle> entities,
        ScriptQueryMode mode)
    {
        SerializedScriptsByEntity scripts;
        if (s_instance && s_instance->m_scriptQuery)
        {
            // visitor が借用する名前と値を、Engine 所有の保存データへコピーする
            const auto collect = [](void* context, EntityHandle entity, AssetGuid guid, std::string_view,
                const ScriptFieldValue* fields, std::size_t count)
            {
                auto& script = (*static_cast<SerializedScriptsByEntity*>(context))[entity].emplace_back(guid);
                for (std::size_t index = 0; index < count; ++index)
                    script.m_fields.emplace(fields[index].m_name, fields[index].m_value);
            };
            if (!s_instance->m_scriptQuery(s_instance->m_scriptRuntime, entities.data(), entities.size(),
                mode, &scripts, collect))
                return std::nullopt;
        }
        return scripts;
    }

#if HESTIA_EDITOR || HESTIA_TEST
    const EntitySlot* ECSSystem::GetLiveEntitySlot(EntityHandle handle) noexcept
    {
        const auto* slot = s_instance == nullptr ? nullptr : s_instance->m_world.FindAliveSlot(handle);
        return slot != nullptr && !slot->m_chunk->GetEntity(slot->m_row)->IsDestroy() ? slot : nullptr;
    }
#endif

#if HESTIA_EDITOR || HESTIA_TEST
    std::span<const EditorProcess> ECSSystem::GetEditorProcesses() noexcept
    {
        return s_instance ? std::span<const EditorProcess>{ s_instance->m_editorProcesses } : std::span<const EditorProcess>{};
    }

    std::optional<std::vector<ComponentTypeId>> ECSSystem::AddEditorProcess(EntityHandle entity, ProcessHandle process)
    {
        const auto* slot = GetLiveEntitySlot(entity);
        if (!slot || process.m_index >= s_instance->m_world.m_processes.size())
            return std::nullopt;

        // Process が要求する型のうち、この操作が増やす型だけを記録する
        auto& world = s_instance->m_world;
        const auto& registered = *world.m_processes[process.m_index];
        const auto& signature = slot->m_archetype->GetSignature().m_types;
        std::vector<ComponentTypeId> added;
        for (const auto type : registered.GetComponents())
        {
            if (!std::ranges::binary_search(signature, type))
                added.push_back(type);
        }
        if (added.empty())
            return added;

        // AddProcess の戻り値は受理を示すため、移行後の構成も確認する
        if (!world.AddProcess(entity, registered.GetInvoke()) || !registered.IsIncludedIn(*slot->m_archetype))
            return std::nullopt;
        return added;
    }

    EditorProcessRemoval ECSSystem::GetEditorProcessRemoval(EntityHandle entity, ProcessHandle process)
    {
        using Status = EditorProcessRemoval::Status;
        const auto* slot = GetLiveEntitySlot(entity);
        if (!slot || process.m_index >= s_instance->m_world.m_processes.size())
            return {};

        // 対象 Process に一致する場合だけ、実行時と同じ規則で削除できる型を求める
        const auto& world = s_instance->m_world;
        const auto& registered = *world.m_processes[process.m_index];
        if (!registered.IsIncludedIn(*slot->m_archetype))
            return {};
        auto types = world.GetRemovableProcessComponents(*slot->m_archetype, registered);
        if (types.empty())
            return { Status::RequiredOrShared, {} };

        for (const auto type : types)
        {
            const auto& info = *world.m_registry->GetInfo(type);
            if (info.size != 0 && !info.capture)
                return { Status::CannotCapture, {} };
        }
        return { Status::Available, std::move(types) };
    }

    std::optional<std::vector<ComponentSnapshot>> ECSSystem::CaptureEditorComponents(EntityHandle entity,
        std::span<const ComponentTypeId> types)
    {
        const auto* slot = GetLiveEntitySlot(entity);
        if (!slot)
            return std::nullopt;

        // 全列のコピーが揃ってから呼び出し元が削除できるようにする
        try
        {
            std::vector<ComponentSnapshot> snapshots;
            snapshots.reserve(types.size());
            for (const auto type : types)
            {
                if (!std::ranges::binary_search(slot->m_archetype->GetSignature().m_types, type))
                    return std::nullopt;

                // Tagの履歴は型だけで復元できる
                const auto& info = *s_instance->m_registry.GetInfo(type);
                if (info.size == 0)
                {
                    snapshots.push_back({ type, {} });
                    continue;
                }

                if (!info.capture)
                    return std::nullopt;
                const auto column = slot->m_archetype->FindColumn(type);
                snapshots.push_back({ type, info.capture(slot->m_chunk->GetElement(column, slot->m_row)) });
            }
            return snapshots;
        }
        catch (...)
        {
            Logger::Error("Could not copy Component values for Editor history");
            return std::nullopt;
        }
    }

    bool ECSSystem::RemoveEditorComponents(EntityHandle entity, std::span<const ComponentTypeId> types)
    {
        return s_instance && s_instance->m_world.RemoveEditorComponents(entity, types);
    }

    bool ECSSystem::RestoreEditorComponents(EntityHandle entity, std::span<const ComponentSnapshot> snapshots)
    {
        return s_instance && s_instance->m_world.RestoreEditorComponents(entity, snapshots);
    }
#endif

    std::vector<const Archetype*> ECSSystem::QueryArchetypes(std::span<const ComponentTypeId> required)
    {
        return s_instance ? s_instance->m_world.QueryArchetypes(required) : std::vector<const Archetype*>{};
    }

    bool ECSSystem::ClearSceneEntities(void* context, void (*clearScripts)(void*))
    {
        return s_instance && s_instance->m_world.ClearSceneEntities(context, clearScripts);
    }

    bool ECSSystem::InstantiateScene(std::span<const SerializedEntity> roots, std::vector<SceneScriptAttachment>& scripts,
        std::span<const EntityHandle> parents, InstantiatedEntityHierarchies* result)
    {
        if (!s_instance || !s_instance->m_isInitialized || s_instance->m_world.m_isRunningProcess ||
            s_instance->m_world.m_isApplyingChanges || s_instance->m_world.m_isEndingFrame)
            return false;

        if (!parents.empty() && parents.size() != roots.size())
            return false;
        for (const auto parent : parents)
        {
            if (parent.IsValid())
            {
                const auto* entity = s_instance->m_world.GetEntity(parent);
                if (!entity || entity->IsDestroy())
                    return false;
            }
        }

        // 全 Entity を先に展開し、Script の生成は SceneSystem へ返す
        InstantiatedEntityHierarchies created;
        const auto firstScript = scripts.size();
        for (std::size_t index = 0; index < roots.size(); ++index)
        {
            const EntityHandle parent = parents.empty() ? EntityHandle{} : parents[index];
            const auto root = s_instance->InstantiateNode(roots[index], parent, nullptr, nullptr, nullptr, &scripts,
                result ? &created.m_entities : nullptr);
            if (root.IsValid())
            {
                created.m_roots.push_back(root);
                if (s_instance->NormalizeStaticHierarchy(root))
                    continue;
            }

            // InstantiateNodeが失敗したルートは破棄予約済み。構築済みのルートとScript対応を戻す
            for (const auto completed : created.m_roots)
                DestroyEntity(completed);
            scripts.resize(firstScript);
            return false;
        }
        if (result)
            *result = std::move(created);
        return true;
    }

    const ComponentRegistry* ECSSystem::GetRegistry() noexcept
    {
        return s_instance && s_instance->m_isInitialized ? &s_instance->m_registry : nullptr;
    }

    EntityHandle ECSSystem::Instantiate(const Prefab& prefab)
    {
        return s_instance ? s_instance->InstantiateImpl(prefab, nullptr, nullptr, nullptr) : EntityHandle{};
    }

    EntityHandle ECSSystem::Instantiate(AssetHandle<Prefab> handle)
    {
        const auto* prefab = AssetSystem::Get(handle);
        return prefab ? Instantiate(*prefab) : EntityHandle{};
    }

    EntityHandle ECSSystem::Instantiate(const Prefab& prefab,
        const Vector3& position, const Quaternion& rotation, const Vector3& scale)
    {
        return s_instance ? s_instance->InstantiateImpl(prefab, &position, &rotation, &scale) : EntityHandle{};
    }

    EntityHandle ECSSystem::Instantiate(AssetHandle<Prefab> handle,
        const Vector3& position, const Quaternion& rotation, const Vector3& scale)
    {
        const auto* prefab = AssetSystem::Get(handle);
        return prefab ? Instantiate(*prefab, position, rotation, scale) : EntityHandle{};
    }

    EntityHandle ECSSystem::InstantiateImpl(const Prefab& prefab,
        const Vector3* position, const Quaternion* rotation, const Vector3* scale)
    {
        if (!m_isInitialized || m_world.m_isRunningProcess || m_world.m_isApplyingChanges || m_world.m_isEndingFrame)
        {
            Logger::Error("Prefab instantiation requires immediate Entity creation");
            return {};
        }

        const auto root = InstantiateNode(prefab.m_root, {}, position, rotation, scale);
        if (root.IsValid() && NormalizeStaticHierarchy(root))
            return root;

        if (root.IsValid())
            DestroyEntity(root);
        Logger::Error("Could not instantiate Prefab: " + prefab.m_name);
        return {};
    }

    EntityHandle ECSSystem::InstantiateNode(const SerializedEntity& source, EntityHandle parent,
        const Vector3* position, const Quaternion* rotation, const Vector3* scale,
        std::vector<SceneScriptAttachment>* sceneScripts, std::vector<EntityHandle>* entities)
    {
        // 保存した構成のArchetypeへ直接生成する
        std::vector<ComponentTypeId> types;
        std::vector<const ComponentInfo*> infos;
        for (const auto& component : source.m_components)
        {
            const auto* info = m_registry.FindInfo(component.m_typeName);
            if (info == nullptr)
            {
                Logger::Error("Unknown serialized Component: " + component.m_typeName);
                return {};
            }
            types.push_back(info->id);
            infos.push_back(info);
        }

        // Entityを生成
        const auto handle = m_world.CreateEntity(types);
        if (!handle.IsValid())
            return {};

        // 保存済みリンクとLocal設定を復元する。3DのWorldは新しい親で再計算する
        if (parent.IsValid())
        {
            // 保存されたStatic構成は階層の全リンクを構築してから正規化する
            if (!EntityHierarchy::PrepareParentChange(m_world, handle, parent))
                return FailPrefabNode(handle, "could not attach child");
            EntityHierarchy::LinkParent(m_world, handle, parent);
            if (auto* transform = m_world.GetComponent<Transform>(handle))
                transform->m_worldDirty = true;
        }

        // コンポーネントのフィールドを保存値で上書きする
        auto* slot = m_world.FindAliveSlot(handle);
        for (size_t index = 0; index < infos.size(); ++index)
        {
            const auto& info = *infos[index];
            const auto& fields = source.m_components[index].m_fields;
            if (info.size == 0)
            {
                if (!fields.empty())
                    return FailPrefabNode(handle, "unregistered fields in " + info.name);
                continue;
            }

            const auto column = slot->m_archetype->FindColumn(info.id);
            auto* destination = slot->m_chunk->GetElement(column, slot->m_row);

            size_t applied = 0;
            for (const auto& field : info.serializeFields)
            {
                const auto value = fields.find(std::string(field.name));
                if (value == fields.end())
                    continue;

                // Setterの呼出
                if (!field.write(destination, handle, value->second))
                    return FailPrefabNode(handle, "could not apply " + info.name + "." + value->first);

                ++applied;
            }
            if (applied != fields.size())
                return FailPrefabNode(handle, "unregistered fields in " + info.name);
        }

        // PrefabのルートにLocal TRSが保存されていれば、Transformを上書きする
        if (position)
        {
            auto* transform = m_world.GetComponent<Transform>(handle);
            if (transform == nullptr || !TransformProcess::SetLocalTRS(*transform,
                *m_world.GetComponent<TransformHierarchy>(handle), *position, *rotation, *scale))
                return FailPrefabNode(handle, "invalid root Local TRS");
        }

        // SceneのActiveを適用してから、後で追加するScriptの対応を記録する
        if (sceneScripts)
        {
            if (!m_world.SetActive(handle, source.m_active))
                return FailPrefabNode(handle, "could not restore Entity Active state");
            for (const auto& script : source.m_scripts)
                sceneScripts->push_back({ handle, &script });
        }

        // 保存データと同じ順で Handle を返し、再展開後の対応付けに使う
        if (entities)
            entities->push_back(handle);
        for (const auto& child : source.m_children)
        {
            if (!InstantiateNode(child, handle, nullptr, nullptr, nullptr, sceneScripts, entities).IsValid())
            {
                DestroyEntity(handle);
                return {};
            }
        }
        return handle;
    }

    EntityHandle ECSSystem::FailPrefabNode(EntityHandle handle, std::string_view reason)
    {
        Logger::Error(reason);
        // 接続済みの子孫も破棄予約する
        DestroyEntity(handle);
        return {};
    }

    bool ECSSystem::SetActive(EntityHandle handle, bool active)
    {
        return s_instance != nullptr && s_instance->m_world.SetActive(handle, active);
    }

    bool ECSSystem::NormalizeStaticHierarchy(EntityHandle root)
    {
        // 親から順に確認し、Dynamicな祖先の下に残ったStaticTagを取り除く
        for (const auto entity : EntityHierarchy::GetAllHierarchy(root))
        {
            const auto parent = EntityHierarchy::GetParent(m_world, entity);
            if (parent.IsValid() && !m_world.HasTag<StaticTag>(parent) &&
                m_world.HasTag<StaticTag>(entity) && !m_world.RemoveTag<StaticTag>(entity))
                return false;
        }
        return true;
    }

    bool ECSSystem::SetStatic(EntityHandle handle, bool isStatic)
    {
        return s_instance && SetStatic(s_instance->m_world, handle, isStatic);
    }

    bool ECSSystem::IsStatic(EntityHandle handle)
    {
        return HasTag<StaticTag>(handle);
    }

    bool ECSSystem::SetStatic(ECSWorld& world, EntityHandle handle, bool isStatic,
        std::vector<EntityHandle>* changed)
    {
        const Entity* entity = world.GetEntity(handle);
        if (!entity || entity->IsDestroy())
            return false;

        auto changes = CollectStaticChanges(world, handle, isStatic);
        if (!ApplyStaticChanges(world, changes, isStatic))
            return false;

        if (changed)
            *changed = std::move(changes);
        return true;
    }

    std::vector<EntityHandle> ECSSystem::CollectStaticChanges(ECSWorld& world, EntityHandle handle, bool isStatic)
    {
        // 対象と子孫を集め、ONなら祖先も対象に含める
        auto entities = EntityHierarchy::GetAllHierarchy(world, std::span{ &handle, 1 });
        if (isStatic)
        {
            for (auto parent = EntityHierarchy::GetParent(world, handle); parent.IsValid();
                parent = EntityHierarchy::GetParent(world, parent))
                entities.push_back(parent);
        }

        std::erase_if(entities, [&](EntityHandle target) { return world.HasTag<StaticTag>(target) == isStatic; });
        return entities;
    }

    bool ECSSystem::ApplyStaticChanges(ECSWorld& world, std::span<const EntityHandle> entities, bool isStatic)
    {
        // 一括変更はChunk走査と同時に行わない
        if (world.m_isRunningProcess || world.m_isApplyingChanges || world.m_isEndingFrame)
            return false;
        if (entities.empty())
            return true;

        // 履歴の適用時も、記録外の親子に波及せず不変条件を保てるか先に検証する
        const std::unordered_set<EntityHandle, EntityHandleHash> changed(entities.begin(), entities.end());
        std::vector<Archetype*> previous;
        previous.reserve(entities.size());
        for (const auto entity : entities)
        {
            const auto* slot = world.FindAliveSlot(entity);
            if (!slot || slot->m_chunk->GetEntity(slot->m_row)->IsDestroy() ||
                world.HasTag<StaticTag>(entity) == isStatic)
                return false;

            const auto& hierarchy = *world.GetComponent<TransformHierarchy>(entity);
            if (isStatic)
            {
                const auto parent = hierarchy.m_parent;
                if (parent.IsValid() && !changed.contains(parent) && !world.HasTag<StaticTag>(parent))
                    return false;
            }
            else if (std::ranges::any_of(hierarchy.m_children, [&](EntityHandle child)
            {
                return !changed.contains(child) && world.HasTag<StaticTag>(child);
            }))
                return false;

            previous.push_back(slot->m_archetype);
        }

        // 移行できなければ、空き行が残る元のArchetypeへ変更済みEntityを戻す
        for (size_t index = 0; index < entities.size(); ++index)
        {
            const bool applied = isStatic ? world.AddTag<StaticTag>(entities[index]) :
                world.RemoveTag<StaticTag>(entities[index]);
            if (applied)
                continue;

            while (index > 0)
            {
                --index;
                world.MoveEntity(*world.FindAliveSlot(entities[index]), *previous[index]);
            }
            return false;
        }

        return true;
    }

    void ECSSystem::RunImpl(ECSProcessPhase phase)
    {
        // Engineから受け取ったphaseの処理をWorldへ委譲する
        m_world.Run(phase);
    }

    void ECSSystem::EndFrameImpl()
    {
        // Transformのリンクを外してから予約済みの行を解放する
        m_world.EndFrame(&EntityHierarchy::UnlinkDestroyed);
    }
}
