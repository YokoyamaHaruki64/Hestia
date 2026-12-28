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
#include "ECS/Component.h"
#include "ECSProcess/Rendering/CameraProcess.h"
#include "ECSProcess/Rendering/DirectionalLightProcess.h"
#include "ECSProcess/Rendering/VolumeProcess.h"
#include "ECSProcess/Rendering/MeshRendererProcess.h"
#include "ECSProcess/Rendering/WorldBoundsProcess.h"
#include "Log/Logger.h"
#include "ECSComponents/Transform/TransformData.h"
#include "ECSProcess/Transform/TransformProcess.h"
#include "ECSComponents/UI/UIData.h"
#include "ECSProcess/UI/UIProcess.h"
#include "ECSProcess/Transform/EntityHierarchy.h"

namespace Hestia
{
    ECSSystem* ECSSystem::s_instance = nullptr;

    ECSSystem::ECSSystem()
        : m_world(m_registry)
    {
    }

    ECSSystem::~ECSSystem()
    {
        Finalize();
    }

    void ECSSystem::Initialize(const ECSSettings& settings)
    {
        assert(!m_isInitialized && !m_isInitializing && s_instance == nullptr);

        // WorldのChunk容量の設定
        [[maybe_unused]] const bool configured = m_world.ConfigureChunkSize(settings.chunkByteSize);
        assert(configured);

        // RegisterECS中だけProcess登録を許可し、必須Component登録後にWorldを有効化する
        s_instance = this;
        m_isInitializing = true;
        m_world.m_acceptsProcessRegistration = true;
        m_processAPI = CreateECSProcessAPI();
        RegisterECS();

        // 登録済みの必須型を渡し、Worldには型IDで構成を管理させる
        const std::array requiredTypes{
            *m_registry.GetId<Name>(), *m_registry.GetId<Tag>(), *m_registry.GetId<Layer>(),
            *m_registry.GetId<TransformHierarchy>(), *m_registry.GetId<TransformVersion>()
        };
        m_world.m_spatialTypes = ECSWorld::SpatialComponentTypes{
            *m_registry.GetId<Transform>(), *m_registry.GetId<UITransform>(), *m_registry.GetId<TransformCache>() };
        m_world.Initialize(requiredTypes);

        m_isInitializing = false;
        m_isInitialized = true;
    }

    void ECSSystem::RegisterECS()
    {
        // 簡略化用マクロとusing宣言。登録の失敗は名前の重複などEngineの不具合のため終了する
        using enum ECSProcessPhase;

        // 保存名は名前空間なしの型名。Componentを登録できるのはEngineだけで、型はすべてHestia内のため衝突しない
#define REGISTER_COMPONENT(Type) \
    if (!RegisterComponent<Type>(#Type).has_value()) \
        Logger::Fatal("ECS: Failed to register the Component " #Type);

#define REGISTER_PROCESS(Type, Phase, Name) \
    if (!RegisterProcess<Type>(Phase, Name)) \
        Logger::Fatal("ECS: Failed to register the Process " #Type);

    // 並列は登録時に明示する。Grainは1ジョブあたりのChunk数
#define REGISTER_PARALLEL_PROCESS(Type, Phase, Name, Grain) \
    if (!RegisterProcess<Type>(Phase, Name, MakeParallel<Type>(Grain))) \
        Logger::Fatal("ECS: Failed to register the Process " #Type);

#define REGISTER_GAME_PROCESS(API, Type, Phase, Name) \
    if (!RegisterGameProcess<API, Type>(Phase, Name)) \
        Logger::Fatal("ECS: Failed to register the Game Process " #Type);

#define REGISTER_PARALLEL_GAME_PROCESS(API, Type, Phase, Name, Grain) \
    if (!RegisterGameProcess<API, Type>(Phase, Name, MakeParallel<Type>(Grain))) \
        Logger::Fatal("ECS: Failed to register the Game Process " #Type);

        // Component登録
        REGISTER_COMPONENT(Name);
        REGISTER_COMPONENT(Tag);
        REGISTER_COMPONENT(StaticTag);
        REGISTER_COMPONENT(Layer);
        REGISTER_COMPONENT(Transform);
        REGISTER_COMPONENT(TransformCache);
        REGISTER_COMPONENT(TransformHierarchy);
        REGISTER_COMPONENT(TransformVersion);
        REGISTER_COMPONENT(Camera);
        REGISTER_COMPONENT(DirectionalLight);
        REGISTER_COMPONENT(Volume);
        REGISTER_COMPONENT(MeshRenderer);
        REGISTER_COMPONENT(WorldBounds);
        REGISTER_COMPONENT(RenderDirty);
        REGISTER_COMPONENT(Canvas);
        REGISTER_COMPONENT(UITransform);
        REGISTER_COMPONENT(UIImage);

        // World 行列とワールド AABB を確定し、視点を更新してから描画を収集する
        // TransformはDynamicの行だけを並列に走査する。Staticの行は変更時にその場で確定する
        REGISTER_PARALLEL_GAME_PROCESS(TransformAPI, TransformProcess, PreRender, "Transform", TransformProcess::PARALLEL_GRAIN);

        // WorldBounds は MeshRenderer に従う Cache のため所属を持たせない（Add Process の一覧にも出ない）
        REGISTER_PARALLEL_PROCESS(WorldBoundsProcess, PreRender, "World Bounds", WorldBoundsProcess::PARALLEL_GRAIN);
        REGISTER_PROCESS(CameraProcess, PreRender, "Camera");
        REGISTER_PROCESS(DirectionalLightProcess, PreRender, "Directional Light");
        REGISTER_GAME_PROCESS(VolumeAPI, VolumeProcess, PreRender, "Volume");
        // Mesh Rendererは変わったDynamicだけを、物体ごとに決まった描画用の配列の行へ並列に書く
        REGISTER_PARALLEL_GAME_PROCESS(MeshRendererAPI, MeshRendererProcess, PreRender, "Mesh Renderer",
            MeshRendererProcess::PARALLEL_GRAIN);

        // Canvas と UI 行列を画像の提出前に確定する
        REGISTER_PROCESS(CanvasProcess, PreRender, "Canvas");
        REGISTER_PROCESS(UITransformProcess, PreRender, "UI Transform");
        REGISTER_PROCESS(UIImageProcess, PreRender, "UI Image");

        // マクロ解除
#undef REGISTER_COMPONENT
#undef REGISTER_PROCESS
#undef REGISTER_PARALLEL_PROCESS
#undef REGISTER_GAME_PROCESS
#undef REGISTER_PARALLEL_GAME_PROCESS
    }

    void ECSSystem::Finalize()
    {
        if (m_world.IsStructureLocked())
        {
            Logger::Error("ECSSystem::Finalize is unavailable in the current ECS state");
            return;
        }

        m_isInitializing = false;
        m_isInitialized = false;
        m_processAPI = {};
        m_processes.clear();
        // ArchetypeのLayoutがRegistry情報を参照するためWorldを先に解放する
        m_world.Finalize();
        m_registry.Finalize();

        if (s_instance == this)
            s_instance = nullptr;
    }

    void ECSSystem::SetEntityActiveChangedCallback(void* context,
        void (*callback)(void*, EntityHandle, bool)) noexcept
    {
        assert(s_instance);
        s_instance->m_world.m_entityActiveChangedContext = context;
        s_instance->m_world.m_entityActiveChanged = callback;
    }

    void ECSSystem::SetStaticEntityChangedCallback(void* context, void (*callback)(void*, EntityHandle)) noexcept
    {
        assert(s_instance);
        s_instance->m_world.SetStaticEntityChangedCallback(context, callback);
    }

    EntityHandle ECSSystem::CreateEntity()
    {
        return CreateEntity<Transform, TransformCache>();
    }

    EntityHandle ECSSystem::CreateEntity(std::span<const ComponentTypeId> componentTypes)
    {
        assert(s_instance);
        return s_instance->m_world.CreateEntity(componentTypes);
    }

    void ECSSystem::DestroyEntity(EntityHandle handle)
    {
        assert(s_instance);

        // 生存中の子孫はTransformから取得し、生成待ちの取消しも含めてWorldに任せる
        const auto hierarchy = EntityHierarchy::GetAllHierarchy(handle);
        const auto additional = std::span{ hierarchy }.subspan(hierarchy.empty() ? 0 : 1);
        s_instance->m_world.DestroyEntity(handle, additional);
    }

    Entity* ECSSystem::GetEntity(EntityHandle handle) noexcept
    {
        assert(s_instance);
        return s_instance->m_world.GetEntity(handle);
    }

    bool ECSSystem::IsLive(EntityHandle handle) noexcept
    {
        const Entity* entity = GetEntity(handle);
        return entity != nullptr && !entity->IsDestroy();
    }

    bool ECSSystem::IsActive(EntityHandle handle) noexcept
    {
        const Entity* entity = GetEntity(handle);
        return entity != nullptr && entity->IsActive();
    }

    bool ECSSystem::IsStructureLocked() noexcept
    {
        assert(s_instance);
        return s_instance->m_world.IsStructureLocked();
    }

    void ECSSystem::NotifyStaticEntityChanged(EntityHandle handle)
    {
        assert(s_instance);
        s_instance->m_world.NotifyStaticEntityChanged(handle);
    }

    const EntitySlot* ECSSystem::GetLiveEntitySlot(EntityHandle handle) noexcept
    {
        assert(s_instance);
        return s_instance->m_world.FindLiveSlot(handle);
    }

    std::span<const RegisteredProcess> ECSSystem::GetProcesses() noexcept
    {
        assert(s_instance);
        return s_instance->m_processes;
    }

    std::optional<std::vector<ComponentTypeId>> ECSSystem::AddProcess(EntityHandle entity, ProcessHandle process)
    {
        const auto* slot = GetLiveEntitySlot(entity);
        if (!slot || process.index >= s_instance->m_world.m_processes.size())
            return std::nullopt;

        // Process が要求する型のうち、この操作が増やす型だけを記録する
        auto& world = s_instance->m_world;
        const auto& registered = *world.m_processes[process.index];
        const auto& signature = slot->archetype->GetSignature().types;
        std::vector<ComponentTypeId> added;
        for (const auto type : registered.GetComponents())
        {
            if (!std::ranges::binary_search(signature, type))
                added.push_back(type);
        }
        if (added.empty())
            return added;

        // AddProcess の戻り値は受理を示すため、移行後の構成も確認する
        if (!world.AddProcess(entity, registered.GetInvoke()) || !registered.IsIncludedIn(*slot->archetype))
            return std::nullopt;
        return added;
    }

    ProcessRemoval ECSSystem::GetProcessRemoval(EntityHandle entity, ProcessHandle process)
    {
        using Status = ProcessRemoval::Status;
        const auto* slot = GetLiveEntitySlot(entity);
        if (!slot || process.index >= s_instance->m_world.m_processes.size())
            return {};

        // 対象 Process に一致する場合だけ、実行時と同じ規則で削除できる型を求める
        const auto& world = s_instance->m_world;
        const auto& registered = *world.m_processes[process.index];
        if (!registered.IsIncludedIn(*slot->archetype))
            return {};
        auto types = world.GetRemovableProcessComponents(*slot->archetype, registered);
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

    std::optional<std::vector<ComponentSnapshot>> ECSSystem::CaptureComponents(EntityHandle entity,
        std::span<const ComponentTypeId> types)
    {
        const auto* slot = GetLiveEntitySlot(entity);
        if (!slot)
            return std::nullopt;

        // 全列のコピーが揃ってから呼び出し元が削除できるようにする
        std::vector<ComponentSnapshot> snapshots;
        snapshots.reserve(types.size());
        for (const auto type : types)
        {
            if (!std::ranges::binary_search(slot->archetype->GetSignature().types, type))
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
            const auto column = slot->archetype->FindColumn(type);
            snapshots.push_back({ type, info.capture(slot->chunk->GetElement(column, slot->row)) });
        }
        return snapshots;
    }

    bool ECSSystem::RemoveComponents(EntityHandle entity, std::span<const ComponentTypeId> types)
    {
        assert(s_instance);
        return s_instance->m_world.RemoveComponents(entity, types);
    }

    bool ECSSystem::RestoreComponents(EntityHandle entity, std::span<const ComponentSnapshot> snapshots)
    {
        assert(s_instance);
        return s_instance->m_world.RestoreComponents(entity, snapshots);
    }

    std::vector<const Archetype*> ECSSystem::QueryArchetypes(std::span<const ComponentTypeId> required)
    {
        assert(s_instance);
        return s_instance->m_world.QueryArchetypes(required);
    }

    bool ECSSystem::ClearSceneEntities(void* context, void (*clearScripts)(void*))
    {
        return s_instance && s_instance->m_world.ClearSceneEntities(context, clearScripts);
    }

    const ComponentRegistry* ECSSystem::GetRegistry() noexcept
    {
        assert(s_instance);
        return &s_instance->m_registry;
    }

    bool ECSSystem::SetActive(EntityHandle handle, bool active)
    {
        assert(s_instance);
        return s_instance->m_world.SetActive(handle, active);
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
