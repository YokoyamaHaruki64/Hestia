/*=============================================================================

 File   : ECSWorld.cpp
 Desc   : Entity配置、Process実行、構造変更を調停する。

------------------------------------------------------------------------------

 Date   : 2026/10/16
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "ECS/ECSWorld.h"

#include <algorithm>
#include <cassert>
#include <new>
#include <string>
#include <type_traits>

#include "ECS/Component.h"
#include "ECS/Entity.h"
#include "Log/Logger.h"
#include "Profiler/Profiler.h"

namespace Hestia
{
    namespace
    {
        // EntityHandleのindexは30bit、generationは32bitで表す
        constexpr uint32_t MAX_ENTITY_INDEX = 0x3fffffffu;

        // 構造変更中の状態を一時的に保持するためのスコープフラグ
        class ScopedFlag
        {
        public:
            explicit ScopedFlag(bool& flag) noexcept
                : m_flag(flag),
                  m_previous(flag)
            {
                m_flag = true;
            }

            ~ScopedFlag()
            {
                m_flag = m_previous;
            }

        private:
            bool& m_flag;
            bool m_previous;
        };

        // 構造変更中の状態を一時的に保持し、終了時に関数を呼び出すためのスコープクラス
        template<class Function>
        class ScopeExit
        {
        public:
            explicit ScopeExit(Function function) noexcept(
                std::is_nothrow_move_constructible_v<Function>)
                : m_function(std::move(function))
            {
                static_assert(std::is_nothrow_invocable_v<Function&>);
            }

            ~ScopeExit() noexcept
            {
                if (m_isActive)
                    m_function();
            }

            void Release() noexcept { m_isActive = false; }

        private:
            Function m_function;
            bool m_isActive = true;
        };

        template<class Function>
        ScopeExit(Function) -> ScopeExit<Function>;
    }

    ECSWorld::ECSWorld(const ComponentRegistry& registry, size_t chunkByteSize)
        : m_registry(&registry),
          m_chunkByteSize(chunkByteSize)
    {
    }

    ECSWorld::~ECSWorld()
    {
        Finalize();
    }

    bool ECSWorld::Initialize(std::span<const ComponentTypeId> requiredTypes)
    {
        if (m_isInitialized || m_chunkByteSize == 0)
            return false;

        // Entity生成と取り外し保護で共用する必須IDを検証する
        m_nameType = m_registry->GetId<Name>();
        m_staticTagType = m_registry->GetId<StaticTag>();
        if (!m_nameType || std::ranges::find(requiredTypes, *m_nameType) == requiredTypes.end())
            return false;
        for (const auto id : requiredTypes)
        {
            if (m_registry->GetInfo(id) == nullptr)
                return false;
        }

        // 取り外し時に必須かどうかを二分探索できるよう、ID順に揃える
        m_requiredTypes.assign(requiredTypes.begin(), requiredTypes.end());
        std::sort(m_requiredTypes.begin(), m_requiredTypes.end());

        // 必須型が揃ってからWorldの使用を許可する
        m_isInitialized = true;
        m_acceptsProcessRegistration = true;
        return true;
    }

    void ECSWorld::Finalize()
    {
        if (m_isRunningProcess || m_isApplyingChanges || m_isEndingFrame)
        {
            Logger::Error("ECSWorld::Finalize is unavailable in the current ECS state");
            return;
        }

        // Registry情報を参照するProcessとArchetypeを先に破棄する
        ScopedFlag applyingChanges(m_isApplyingChanges);
        m_isRunningProcess = false;
        m_isEndingFrame = false;
        m_pendingChanges.clear();
        m_pendingDestroy.clear();
        ClearEntitySearchResults();
        SetStaticEntityChangedCallback(nullptr, nullptr);
        m_staticTagType.reset();
        m_entityActiveChanged = nullptr;
        m_entityActiveChangedContext = nullptr;

        m_processIndices.clear();
        m_processes.clear();
        m_archetypes.clear();
#if HESTIA_PROFILER_ENABLED
        m_profileCreatedCount = m_profileDestroyedCount = m_profileMoveCount = 0;
#endif
        m_entitySlots.clear();
        m_freeIndices.clear();
        m_nameType.reset();
        m_requiredTypes.clear();
        m_spatialTypes.reset();
        m_isInitialized = false;
        m_acceptsProcessRegistration = false;
    }

    bool ECSWorld::CanRegisterProcess(ECSProcessInvoke key) const
    {
        // 初回の実行・Entity生成までは登録を許可し、同じ関数の重複も拒否する
        if (!m_acceptsProcessRegistration || key == nullptr ||
            m_isRunningProcess || m_isApplyingChanges || m_isEndingFrame)
        {
            Logger::Error("ECSWorld::RegisterProcess is unavailable in the current ECS state");
            return false;
        }

        if (m_processIndices.contains(key))
        {
            Logger::Error("Duplicate ECS Process registration");
            return false;
        }

        return true;
    }

    bool ECSWorld::RegisterProcessImpl(
        ECSProcessInvoke key,
        std::unique_ptr<ECSProcess> process)
    {
        // 登録完了まで Process の検索表と Archetype の一覧を更新しない
#if HESTIA_EDITOR
        std::vector<Archetype*> matches;
#endif
        for (const auto& [signature, archetype] : m_archetypes)
        {
            if (process->CanExecute(*archetype))
                process->RegisterArchetype(*archetype);
#if HESTIA_EDITOR
            if (process->IsIncludedIn(*archetype))
            {
                archetype->m_matchingProcesses.reserve(archetype->m_matchingProcesses.size() + 1);
                matches.push_back(archetype.get());
            }
#endif
        }

        // Map登録後のProcess追加で再確保しないよう、両コンテナを先に準備する
        m_processes.reserve(m_processes.size() + 1);
        m_processIndices.reserve(m_processIndices.size() + 1);
        const size_t index = m_processes.size();
        if (!m_processIndices.emplace(key, index).second)
        {
            Logger::Error("ECS Process registration failed");
            return false;
        }

        m_processes.push_back(std::move(process));
#if HESTIA_EDITOR
        // Process の登録が成功してから、所属一覧を Archetype から引けるようにする
        for (auto* archetype : matches)
            archetype->m_matchingProcesses.push_back({ index });
#endif
        return true;
    }

    bool ECSWorld::ConfigureChunkSize(size_t chunkByteSize) noexcept
    {
        if (m_isInitialized || chunkByteSize == 0)
            return false;

        m_chunkByteSize = chunkByteSize;
        return true;
    }

    bool ECSWorld::ReserveSlot(EntityHandle& handle)
    {
        // Free Slotがあれば再利用し、なければ新しいSlotを追加する
        if (!m_freeIndices.empty())
        {
            const uint32_t index = m_freeIndices.back();
            m_freeIndices.pop_back();
            EntitySlot& slot = m_entitySlots[index];
            slot.m_state = EntitySlotState::PendingCreate;
            slot.m_archetype = nullptr;
            slot.m_chunk = nullptr;
            slot.m_row = 0;
            handle = { index, slot.m_generation };
            return true;
        }

        if (m_entitySlots.size() > MAX_ENTITY_INDEX)
            return false;

        // Slot返却時に確保せず済むよう、必要な容量をSlot追加より先にまとめて確保する
        const size_t requiredCapacity = m_entitySlots.size() + 1;
        const size_t freeCapacity = m_freeIndices.capacity();
        if (freeCapacity < requiredCapacity)
            m_freeIndices.reserve(std::max(requiredCapacity, freeCapacity + freeCapacity / 2));

        const uint32_t index = static_cast<uint32_t>(m_entitySlots.size());
        m_entitySlots.emplace_back();
        EntitySlot& slot = m_entitySlots.back();
        slot.m_generation = 1;
        slot.m_state = EntitySlotState::PendingCreate;
        handle = { index, slot.m_generation };
        return true;
    }

    void ECSWorld::ReleaseSlot(uint32_t index) noexcept
    {
        // generationを進めて旧Handleを無効化し、予約済みの空きSlot列へ返す
        assert(index < m_entitySlots.size());
        EntitySlot& slot = m_entitySlots[index];
        slot.m_state = EntitySlotState::Free;
        slot.m_archetype = nullptr;
        slot.m_chunk = nullptr;
        slot.m_row = 0;
        ++slot.m_generation;

        // generation 0は無効Handle用に予約する
        if (slot.m_generation == 0)
            slot.m_generation = 1;

        assert(m_freeIndices.size() < m_freeIndices.capacity());
        m_freeIndices.push_back(index);
    }

    EntitySlot* ECSWorld::FindSlot(EntityHandle handle) noexcept
    {
        // Handleの形式・index・generationとSlot状態を照合して特定する
        if (!handle.IsValid() || handle.m_index >= m_entitySlots.size())
            return nullptr;

        EntitySlot& slot = m_entitySlots[handle.m_index];
        if (slot.m_generation != handle.m_generation ||
            slot.m_state == EntitySlotState::Free)
            return nullptr;

        return &slot;
    }

    const EntitySlot* ECSWorld::FindSlot(EntityHandle handle) const noexcept
    {
        if (!handle.IsValid() || handle.m_index >= m_entitySlots.size())
            return nullptr;

        const EntitySlot& slot = m_entitySlots[handle.m_index];
        if (slot.m_generation != handle.m_generation ||
            slot.m_state == EntitySlotState::Free)
            return nullptr;

        return &slot;
    }

    EntitySlot* ECSWorld::FindAliveSlot(EntityHandle handle) noexcept
    {
        // PendingCreateにはまだEntity実体がないためAliveだけを返す
        EntitySlot* slot = FindSlot(handle);
        if (slot == nullptr || slot->m_state != EntitySlotState::Alive)
            return nullptr;

        return slot;
    }

    const EntitySlot* ECSWorld::FindAliveSlot(EntityHandle handle) const noexcept
    {
        const EntitySlot* slot = FindSlot(handle);
        if (slot == nullptr || slot->m_state != EntitySlotState::Alive)
            return nullptr;

        return slot;
    }

    EntityHandle ECSWorld::CreateEntity()
    {
        return RequestCreate(m_requiredTypes);
    }

    EntityHandle ECSWorld::CreateEntity(std::span<const ComponentTypeId> componentTypes)
    {
        // 指定構成を検証し、必須Componentが欠けたEntityの生成を防ぐ
        for (ComponentTypeId type : m_requiredTypes)
        {
            if (std::ranges::find(componentTypes, type) == componentTypes.end())
            {
                Logger::Error("CreateEntity requires all mandatory Component types");
                return {};
            }
        }
        for (ComponentTypeId type : componentTypes)
        {
            if (m_registry->GetInfo(type) == nullptr)
            {
                Logger::Error("CreateEntity references an unregistered Component type");
                return {};
            }
        }

        // Sceneと生成関数の双方で、座標系とCacheの組を生成時に確定する
        if (m_spatialTypes)
        {
            const auto& spatial = *m_spatialTypes;
            const auto contains = [&](ComponentTypeId type) {
                return std::ranges::find(componentTypes, type) != componentTypes.end();
            };
            if (contains(spatial.m_transform) == contains(spatial.m_uiTransform) || !contains(spatial.m_cache))
            {
                Logger::Warning("CreateEntity requires one coordinate Transform and its Cache");
                return {};
            }
        }

        return RequestCreate(componentTypes);
    }

    EntityHandle ECSWorld::RequestCreate(std::span<const ComponentTypeId> componentTypes)
    {
        if (!m_isInitialized || m_isApplyingChanges || m_isEndingFrame)
        {
            Logger::Error("CreateEntity is unavailable in the current ECS state");
            return {};
        }

        // Entity生成以降はWorldの実行設定が始まるためProcess登録を閉じる
        m_acceptsProcessRegistration = false;

        // ID列は呼び出し元が所有するため、生成要求にコピーして保持する
        ChangeRequest request;
        request.m_kind = ChangeKind::Create;
        request.m_entity = {};
        request.m_componentTypes.assign(componentTypes.begin(), componentTypes.end());

        if (m_isRunningProcess)
        {
            // Slot予約後にqueue確保で失敗してHandleだけ残る事態を避ける
            m_pendingChanges.reserve(m_pendingChanges.size() + 1);
        }

        // Handleを先に予約し、実行中なら生成を次の変更反映まで保留する
        if (!ReserveSlot(request.m_entity))
        {
            Logger::Error("EntityHandle reservation failed");
            return {};
        }

        const EntityHandle handle = request.m_entity;
        if (m_isRunningProcess)
        {
            m_pendingChanges.push_back(std::move(request));
            return handle;
        }

        ApplyChange(std::move(request));
        return FindAliveSlot(handle) != nullptr ? handle : EntityHandle{};
    }

    bool ECSWorld::ApplyCreate(EntityHandle handle, std::vector<ComponentTypeId> componentTypes)
    {
        EntitySlot* slot = FindSlot(handle);
        if (slot == nullptr || slot->m_state != EntitySlotState::PendingCreate)
            return false;

        // 構造変更の反映時に署名を解決し、対応するChunkに直接生成する
        Archetype* archetype = GetOrCreateArchetype({ std::move(componentTypes) });
        return archetype != nullptr && ConstructEntity(handle, *slot, *archetype);
    }

    bool ECSWorld::ConstructEntity(EntityHandle handle, EntitySlot& slot, Archetype& archetype)
    {
        Chunk& chunk = archetype.GetOrCreateWritableChunk();
        const size_t row = chunk.GetEntityCount();

        if (chunk.ConstructEntity(row, handle, true) == nullptr)
            return false;

        // 構築途中で失敗した場合は、追加済みの列とEntityだけを片付ける
        size_t constructedColumns = 0;
        ScopeExit rollback([&]() noexcept
        {
            while (constructedColumns > 0)
                chunk.DestroyComponent(--constructedColumns, row);

            chunk.DestroyEntity(row);
        });

        // 構成に含まれるComponentを既定構築し、NameにEntity indexを反映する
        for (; constructedColumns < archetype.GetLayout().m_components.size();
            ++constructedColumns)
            chunk.ConstructDefault(constructedColumns, row);

        const size_t nameColumn = archetype.FindColumn(*m_nameType);
        Name* name = static_cast<Name*>(chunk.GetElement(nameColumn, row));
        name->m_value = "Entity" + std::to_string(handle.m_index);

        // すべての構築が済んでから行を確定し、Slotを公開する
        chunk.CommitRow(row);
        slot.m_state = EntitySlotState::Alive;
        slot.m_archetype = &archetype;
        slot.m_chunk = &chunk;
        slot.m_row = row;
        rollback.Release();
#if HESTIA_PROFILER_ENABLED
        ++archetype.m_profileEntityCount;
        if (Profiler::WantsEcsStats())
            ++m_profileCreatedCount;
#endif

        // Scene 復元などで生成時から Static の場合も最初の同期に含める
        if (m_staticEntityChanged && HasStaticTag(archetype))
            m_staticEntityChanged(m_staticEntityChangedContext, handle);
        return true;
    }

    Entity* ECSWorld::GetEntity(EntityHandle handle) noexcept
    {
        if (m_isApplyingChanges)
            return nullptr;

        EntitySlot* slot = FindAliveSlot(handle);
        return slot == nullptr ? nullptr : slot->m_chunk->GetEntity(slot->m_row);
    }

    const Entity* ECSWorld::GetEntity(EntityHandle handle) const noexcept
    {
        if (m_isApplyingChanges)
            return nullptr;

        const EntitySlot* slot = FindAliveSlot(handle);
        return slot == nullptr ? nullptr : slot->m_chunk->GetEntity(slot->m_row);
    }

    std::optional<SerializedEntity> ECSWorld::SerializeEntity(EntityHandle handle) const
    {
        // Getterが参照できる状態でだけChunkから値を取得する
        if (m_isApplyingChanges)
            return std::nullopt;

        const EntitySlot* slot = FindAliveSlot(handle);
        if (slot == nullptr || slot->m_chunk->GetEntity(slot->m_row)->IsDestroy())
            return std::nullopt;

        // 列を持たないTagも保存構成に含める
        const auto& types = slot->m_archetype->GetSignature().m_types;
        const Chunk& chunk = *slot->m_chunk;
        SerializedEntity result{ handle, {} };
        result.m_active = chunk.GetEntity(slot->m_row)->IsActive();
        result.m_components.reserve(types.size());
        size_t column = 0;
        for (const auto type : types)
        {
            const ComponentInfo& info = *m_registry->GetInfo(type);
            auto& component = result.m_components.emplace_back(info.name);
            if (info.size == 0)
                continue;

            component.m_fields.reserve(info.serializeFields.size());
            const void* source = chunk.GetElement(column++, slot->m_row);
            for (const auto& field : info.serializeFields)
                component.m_fields.emplace(field.name, field.read(source, handle));
        }

        return result;
    }

    void ECSWorld::SetStaticEntityChangedCallback(void* context, void (*callback)(void*, EntityHandle)) noexcept
    {
        m_staticEntityChangedContext = context;
        m_staticEntityChanged = callback;
    }

    bool ECSWorld::HasStaticTag(const Archetype& archetype) const
    {
        // 構造変更中の HasTag は利用できないので確定した署名を直接調べる
        return m_staticTagType && std::ranges::binary_search(archetype.GetSignature().m_types, *m_staticTagType);
    }

    void ECSWorld::NotifyStaticEntityChanged(EntityHandle handle) const
    {
        if (m_staticEntityChanged && m_staticTagType && HasTag(handle, *m_staticTagType))
            m_staticEntityChanged(m_staticEntityChangedContext, handle);
    }

    bool ECSWorld::SetActive(EntityHandle handle, bool active)
    {
        // 破棄予約を含む実行可否とActive設定を混同しないよう、生存中の対象だけを扱う
        Entity* entity = GetEntity(handle);
        if (entity == nullptr || entity->IsDestroy())
            return false;

        if (entity->IsActive() == active)
            return true;

        // 通知先はEntity構成を変え得るため、Entityへの借用は通知前に使い終える
        entity->SetActive(active);
        NotifyStaticEntityChanged(handle);
        if (m_entityActiveChanged != nullptr)
            m_entityActiveChanged(m_entityActiveChangedContext, handle, active);

        return true;
    }

    bool ECSWorld::SetName(EntityHandle handle, std::string_view name)
    {
        const Entity* entity = GetEntity(handle);
        if (entity == nullptr || entity->IsDestroy())
            return false;

        GetComponent<Name>(handle)->m_value.assign(name);
        return true;
    }

    bool ECSWorld::SetTag(EntityHandle handle, std::string_view tag)
    {
        const Entity* entity = GetEntity(handle);
        if (entity == nullptr || entity->IsDestroy())
            return false;

        GetComponent<Tag>(handle)->m_value.assign(tag);
        return true;
    }

    EntityHandle ECSWorld::FindFirstEntityByName(std::string_view name) const noexcept
    {
        if (m_isApplyingChanges || !m_nameType)
            return {};

        // Nameは必須Componentなので、各Archetypeで列を一度だけ解決する
        for (const auto& [signature, archetype] : m_archetypes)
        {
            const size_t column = archetype->FindColumn(*m_nameType);
            for (size_t chunkIndex = 0; chunkIndex < archetype->GetChunkCount(); ++chunkIndex)
            {
                const Chunk& chunk = archetype->GetChunk(chunkIndex);
                const auto entities = chunk.GetEntities();
                for (size_t row = 0; row < entities.size(); ++row)
                {
                    const auto* value = static_cast<const Name*>(chunk.GetElement(column, row));
                    if (!entities[row].IsDestroy() && value->m_value == name)
                        return entities[row].GetHandle();
                }
            }
        }

        return {};
    }

    EntitySearchResult ECSWorld::FindEntitiesByTag(std::string_view tag)
    {
        // 空文字列は未設定なので、タグとの一致対象から外す
        ClearEntitySearchResults();
        if (tag.empty() || m_isApplyingChanges || !m_isInitialized)
            return {};

        // 一度の走査で一致した Handle を再利用可能な作業配列に集める
        const ComponentTypeId tagType = *m_registry->GetId<Tag>();
        for (const auto& [signature, archetype] : m_archetypes)
        {
            const size_t column = archetype->FindColumn(tagType);
            for (size_t chunkIndex = 0; chunkIndex < archetype->GetChunkCount(); ++chunkIndex)
            {
                const Chunk& chunk = archetype->GetChunk(chunkIndex);
                const auto entities = chunk.GetEntities();
                for (size_t row = 0; row < entities.size(); ++row)
                {
                    const auto* value = static_cast<const Tag*>(chunk.GetElement(column, row));
                    if (entities[row].IsDestroy() || value->m_value != tag)
                        continue;

                    m_searchResults.push_back(entities[row].GetHandle());
                }
            }
        }

        return { m_searchResults.data(), m_searchResults.size() };
    }

    EntitySearchResult ECSWorld::FindEntitiesWithProcess(ECSProcessInvoke process)
    {
        ClearEntitySearchResults();
        if (m_isApplyingChanges)
            return {};

        const auto found = m_processIndices.find(process);
        if (found == m_processIndices.end())
            return {};

        // Processの条件はEntity単位ではなくArchetype単位で照合する
        const ECSProcess& registered = *m_processes[found->second];
        for (const auto& [signature, archetype] : m_archetypes)
        {
            if (!registered.IsIncludedIn(*archetype))
                continue;

            for (size_t chunkIndex = 0; chunkIndex < archetype->GetChunkCount(); ++chunkIndex)
            {
                const Chunk& chunk = archetype->GetChunk(chunkIndex);
                for (const Entity& entity : chunk.GetEntities())
                {
                    if (entity.IsDestroy())
                        continue;

                    m_searchResults.push_back(entity.GetHandle());
                }
            }
        }

        return { m_searchResults.data(), m_searchResults.size() };
    }

    bool ECSWorld::TryGetPendingDestroy(size_t index, EntityHandle& handle) const noexcept
    {
        if (index >= m_pendingDestroy.size())
            return false;

        // OnDestroyから破棄要求が増えても、Game側には配列への参照を渡さない
        handle = m_pendingDestroy[index];
        return true;
    }

    void ECSWorld::AppendChange(ChangeRequest request)
    {
        // 要求保存に失敗した場合は例外を操作境界へ伝える
        m_pendingChanges.push_back(request);
    }

    void ECSWorld::DestroyEntity(EntityHandle handle, std::span<const EntityHandle> additional)
    {
        if (!m_isInitialized || m_isApplyingChanges || m_isEndingFrame)
        {
            Logger::Error("DestroyEntity is unavailable in the current ECS state");
            return;
        }

        EntitySlot* slot = FindSlot(handle);
        if (slot == nullptr)
        {
            Logger::Error("DestroyEntity received an invalid EntityHandle");
            return;
        }

        // PendingCreateは生成要求を取消し、AliveはFrame末尾の破棄列へ送る
        if (slot->m_state == EntitySlotState::PendingCreate)
        {
            if (m_isRunningProcess)
                AppendChange({ handle, nullptr, ChangeKind::CancelCreate });

            if (!m_isRunningProcess)
                ReleaseSlot(handle.m_index);
            return;
        }

        Entity* entity = slot->m_chunk->GetEntity(slot->m_row);
        if (entity->IsDestroy())
            return;

        // 一部だけ予約される事態を避けるため、全件分のqueue容量を先に確保する
        const size_t requiredCapacity = m_pendingDestroy.size() + 1 + additional.size();
        const size_t pendingCapacity = m_pendingDestroy.capacity();
        if (requiredCapacity > pendingCapacity)
            m_pendingDestroy.reserve(std::max(requiredCapacity, pendingCapacity + pendingCapacity / 2));

        // 渡されたEntityを入力順に予約し、実体の解放はEndFrameまで遅らせる
        m_pendingDestroy.push_back(handle);
        // 破棄予約後の HasTag は false になるため予約前に通知する
        NotifyStaticEntityChanged(handle);
        entity->MarkDestroy();
        for (const auto target : additional)
        {
            m_pendingDestroy.push_back(target);
            EntitySlot* targetSlot = FindAliveSlot(target);
            NotifyStaticEntityChanged(target);
            targetSlot->m_chunk->GetEntity(targetSlot->m_row)->MarkDestroy();
        }
    }

    bool ECSWorld::HasTag(EntityHandle handle, ComponentTypeId tag) const
    {
        const auto* slot = m_isApplyingChanges ? nullptr : FindAliveSlot(handle);
        if (!slot || slot->m_chunk->GetEntity(slot->m_row)->IsDestroy())
            return false;

        return std::ranges::binary_search(slot->m_archetype->GetSignature().m_types, tag);
    }

    bool ECSWorld::ChangeTag(EntityHandle handle, ComponentTypeId tag, ChangeKind kind)
    {
        if (!m_isInitialized || m_isApplyingChanges || m_isEndingFrame ||
            (kind == ChangeKind::RemoveTag && IsPermanentComponent(tag)))
            return false;

        // 生成予約済みのHandleも受け付け、生成と同じ順序で反映する
        const auto* slot = FindSlot(handle);
        if (!slot || (slot->m_state == EntitySlotState::Alive &&
            slot->m_chunk->GetEntity(slot->m_row)->IsDestroy()))
            return false;

        ChangeRequest request{ handle, nullptr, kind };
        request.m_tag = tag;
        if (!m_isRunningProcess)
            return ApplyChange(std::move(request));

        AppendChange(std::move(request));
        return true;
    }

    bool ECSWorld::AddProcess(EntityHandle handle, ECSProcessInvoke process)
    {
        if (!m_isInitialized || m_isApplyingChanges || m_isEndingFrame)
        {
            Logger::Error("AddProcess is unavailable in the current ECS state");
            return false;
        }

        if (!m_processIndices.contains(process))
        {
            Logger::Error("AddProcess references an unregistered Process");
            return false;
        }

        EntitySlot* slot = FindSlot(handle);
        if (slot == nullptr || (slot->m_state == EntitySlotState::Alive &&
            slot->m_chunk->GetEntity(slot->m_row)->IsDestroy()))
        {
            Logger::Error("AddProcess received an invalid or destroy-reserved EntityHandle");
            return false;
        }

        const ChangeRequest request{ handle, process, ChangeKind::AddProcess };
        if (m_isRunningProcess)
            AppendChange(request);
        else
            ApplyChange(request);

        return true;
    }

    void ECSWorld::RemoveProcess(EntityHandle handle, ECSProcessInvoke process)
    {
        if (!m_isInitialized || m_isApplyingChanges || m_isEndingFrame)
        {
            Logger::Error("RemoveProcess is unavailable in the current ECS state");
            return;
        }

        if (!m_processIndices.contains(process))
        {
            Logger::Error("RemoveProcess references an unregistered Process");
            return;
        }

        EntitySlot* slot = FindSlot(handle);
        if (slot == nullptr || (slot->m_state == EntitySlotState::Alive &&
            slot->m_chunk->GetEntity(slot->m_row)->IsDestroy()))
        {
            Logger::Error("RemoveProcess received an invalid or destroy-reserved EntityHandle");
            return;
        }

        const ChangeRequest request{ handle, process, ChangeKind::RemoveProcess };
        if (m_isRunningProcess)
        {
            AppendChange(request);
            return;
        }

        ApplyChange(request);
    }

    Archetype* ECSWorld::GetOrCreateArchetype(ArchetypeSignature signature)
    {
        // Signatureを正規化して、同じComponent構成のLayoutを共有する
        std::sort(signature.m_types.begin(), signature.m_types.end());
        signature.m_types.erase(std::unique(signature.m_types.begin(),
            signature.m_types.end()), signature.m_types.end());

        // すでに存在するArchetypeを返す
        const auto existing = m_archetypes.find(signature.m_types);
        if (existing != m_archetypes.end())
            return existing->second.get();

        // 新しいArchetypeの構築
        auto archetype = std::make_unique<Archetype>(
            *m_registry, std::move(signature), m_chunkByteSize);

        if (!archetype->IsValid())
            return nullptr;

        Archetype* result = archetype.get();
#if HESTIA_PROFILER_ENABLED
        // Tagを含む署名を登録時に文字列化し、Worldの解放後も履歴から参照できるようにする
        std::string label;
        for (const auto type : result->GetSignature().m_types)
        {
            if (!label.empty())
                label += ", ";
            label += m_registry->GetInfo(type)->name;
        }
        result->m_profileLabel = Profiler::RegisterScopeName(label);
#endif

        // 実行条件と所属条件を個別に照合し、各用途の一覧を更新する
        try
        {
            for (std::size_t index = 0; index < m_processes.size(); ++index)
            {
                auto& process = *m_processes[index];
                if (process.CanExecute(*result))
                    process.RegisterArchetype(*result);
#if HESTIA_EDITOR
                if (process.IsIncludedIn(*result))
                    result->m_matchingProcesses.push_back({ index });
#endif
            }

            // 構築済みArchetypeをMapに登録する。例外が発生した場合はProcess登録を巻き戻す
            auto it = m_archetypes.try_emplace(result->GetSignature().m_types).first;
            it->second = std::move(archetype);
        }
        catch (...)
        {
            for (const auto& process : m_processes)
                process->UnregisterArchetype(*result);

            Logger::Error("ECS Archetype registration failed");
            return nullptr;
        }
        return result;
    }

    bool ECSWorld::ApplyChange(ChangeRequest request)
    {
        // queue反映時点でHandleと破棄状態を確認し、無効化された要求を捨てる
        ScopedFlag applyingChanges(m_isApplyingChanges);

        try
        {
            EntitySlot* slot = FindSlot(request.m_entity);

            // 新しいEntityの構築
            if (request.m_kind == ChangeKind::Create)
            {
                // 生成要求の反映に失敗した場合はSlotを解放して無効化する
                if (!slot || slot->m_state != EntitySlotState::PendingCreate)
                    return false;
                if (ApplyCreate(request.m_entity, std::move(request.m_componentTypes)))
                    return true;

                ReleaseSlot(request.m_entity.m_index);
                return false;
            }

            // FlushChangesの事前走査でSlotを解放済みのため、ここでは何もしない
            if (request.m_kind == ChangeKind::CancelCreate)
                return true;

            // ↓構造変更系

            // Aliveかつ破棄予約済みのEntityは構造変更を受け付けない
            if (slot == nullptr || slot->m_state != EntitySlotState::Alive ||
                slot->m_chunk->GetEntity(slot->m_row)->IsDestroy())
                return false;

            if (request.m_kind == ChangeKind::AddTag || request.m_kind == ChangeKind::RemoveTag)
                return ApplyTagChange(*slot, request.m_tag, request.m_kind == ChangeKind::AddTag);

            const auto processIt = m_processIndices.find(request.m_process);
            if (processIt == m_processIndices.end())
                return false;

            // Processの所属に従ってArchetypeを移行する
            ApplyComponentChange(*slot, *m_processes[processIt->second],
                request.m_kind == ChangeKind::AddProcess);
            return true;
        }
        catch (...)
        {
            // 例外が発生した場合は、Create要求ならSlotを解放して無効化する
            EntitySlot* slot = FindSlot(request.m_entity);
            if (request.m_kind == ChangeKind::Create && slot != nullptr &&
                slot->m_state == EntitySlotState::PendingCreate)
                ReleaseSlot(request.m_entity.m_index);

            Logger::Error("ECS change request failed");
            return false;
        }
    }

    bool ECSWorld::ApplyTagChange(EntitySlot& slot, ComponentTypeId tag, bool add)
    {
        const auto& current = slot.m_archetype->GetSignature().m_types;
        const auto found = std::ranges::lower_bound(current, tag);
        const bool contains = found != current.end() && *found == tag;
        if (contains == add)
            return true;

        // 現在の構成を複製し、Tagの差分だけを移行先へ適用する
        ArchetypeSignature signature{ current };
        const auto position = signature.m_types.begin() + (found - current.begin());
        if (add)
            signature.m_types.insert(position, tag);
        else
            signature.m_types.erase(position);

        auto* destination = GetOrCreateArchetype(std::move(signature));
        return destination && MoveEntity(slot, *destination);
    }

    void ECSWorld::ApplyComponentChange(EntitySlot& slot,
        ECSProcess& process, bool add)
    {
        // 保留された要求も、適用時点のArchetypeで反対側の座標系がないことを確認する
        const ArchetypeSignature& current = slot.m_archetype->GetSignature();
        if (!add && !process.IsIncludedIn(*slot.m_archetype))
            return;

        const auto requirements = process.GetComponents();
        if (add && m_spatialTypes)
        {
            const auto& spatial = *m_spatialTypes;
            const auto requests = [&](ComponentTypeId type) {
                return std::ranges::find(requirements, type) != requirements.end();
            };
            if ((requests(spatial.m_transform) && std::ranges::binary_search(current.m_types, spatial.m_uiTransform)) ||
                (requests(spatial.m_uiTransform) && std::ranges::binary_search(current.m_types, spatial.m_transform)))
            {
                Logger::Warning("AddProcess would change the Entity coordinate system");
                return;
            }
        }

        // 現在のSignatureへProcess要求を加減して移行先構成を作る
        ArchetypeSignature destination;
        destination.m_types = current.m_types;

        if (add)
        {
            destination.m_types.insert(destination.m_types.end(), requirements.begin(), requirements.end());
        }
        else
        {
            // 保護されないComponentは移行先から削除する
            for (const auto type : GetRemovableProcessComponents(*slot.m_archetype, process))
                std::erase(destination.m_types, type);
        }

        std::sort(destination.m_types.begin(), destination.m_types.end());

        // 重複するComponentを除去する
        destination.m_types.erase(std::unique(destination.m_types.begin(),
            destination.m_types.end()), destination.m_types.end());

        if (destination == current)
            return;

        Archetype* archetype = GetOrCreateArchetype(std::move(destination));
        if (archetype == nullptr || !MoveEntity(slot, *archetype))
            Logger::Error("ECS structure change preparation failed");
    }

    bool ECSWorld::IsPermanentComponent(ComponentTypeId type) const
    {
        // 座標系のComponentと共用Cacheは生成から破棄まで保持する
        return std::ranges::binary_search(m_requiredTypes, type) ||
            (m_spatialTypes && (type == m_spatialTypes->m_transform ||
                type == m_spatialTypes->m_uiTransform || type == m_spatialTypes->m_cache));
    }

    std::vector<ComponentTypeId> ECSWorld::GetRemovableProcessComponents(const Archetype& archetype,
        const ECSProcess& process) const
    {
        // 現在一致している他の Process の要求を集める
        std::unordered_set<ComponentTypeId> shared;
        for (const auto& other : m_processes)
        {
            if (other.get() == &process || !other->IsIncludedIn(archetype))
                continue;

            const auto components = other->GetComponents();
            shared.insert(components.begin(), components.end());
        }

        // 現在の構成にある Component のうち、必須でも共有でもない要求だけを返す
        const auto& types = archetype.GetSignature().m_types;
        std::vector<ComponentTypeId> removable;
        for (const auto type : process.GetComponents())
        {
            if (!IsPermanentComponent(type) && !shared.contains(type) && std::ranges::binary_search(types, type))
                removable.push_back(type);
        }
        return removable;
    }

#if HESTIA_EDITOR || HESTIA_TEST
    bool ECSWorld::RemoveEditorComponents(EntityHandle entity, std::span<const ComponentTypeId> types)
    {
        if (!m_isInitialized || m_isRunningProcess || m_isApplyingChanges || m_isEndingFrame)
            return false;
        auto* slot = FindAliveSlot(entity);
        if (!slot || slot->m_chunk->GetEntity(slot->m_row)->IsDestroy())
            return false;

        // 記録済みの全 Component が残っているときだけ、一度の移行で取り除く
        auto signature = slot->m_archetype->GetSignature();
        for (const auto type : types)
        {
            const auto found = std::ranges::lower_bound(signature.m_types, type);
            if (found == signature.m_types.end() || *found != type || IsPermanentComponent(type))
                return false;
            signature.m_types.erase(found);
        }

        ScopedFlag applyingChanges(m_isApplyingChanges);
        auto* destination = GetOrCreateArchetype(std::move(signature));
        return destination && MoveEntity(*slot, *destination);
    }

    bool ECSWorld::RestoreEditorComponents(EntityHandle entity, std::span<const ComponentSnapshot> snapshots)
    {
        if (!m_isInitialized || m_isRunningProcess || m_isApplyingChanges || m_isEndingFrame || snapshots.empty())
            return false;
        auto* slot = FindAliveSlot(entity);
        if (!slot || slot->m_chunk->GetEntity(slot->m_row)->IsDestroy())
            return false;

        // 既存 Component を上書きせず、復元する全列を一度の移行で追加する
        auto signature = slot->m_archetype->GetSignature();
        for (const auto& snapshot : snapshots)
        {
            const auto found = std::ranges::lower_bound(signature.m_types, snapshot.m_type);
            if (found != signature.m_types.end() && *found == snapshot.m_type)
                return false;
            signature.m_types.insert(found, snapshot.m_type);
        }

        ScopedFlag applyingChanges(m_isApplyingChanges);
        auto* destination = GetOrCreateArchetype(std::move(signature));
        return destination && MoveEntity(*slot, *destination, snapshots);
    }
#endif

    bool ECSWorld::MoveEntity(EntitySlot& slot, Archetype& destination, std::span<const ComponentSnapshot> snapshots)
    {
        // 移行元のArchetype、Chunk、rowを保持する
        Archetype* const sourceArchetype = slot.m_archetype;
        Chunk* const sourceChunk = slot.m_chunk;
        const size_t sourceRow = slot.m_row;
        const Entity* sourceEntity = sourceChunk->GetEntity(sourceRow);
        const auto& sourceColumns = sourceArchetype->GetLayout().m_components;

        // 移行先のChunkを取得し、移行先rowを確定する
        Chunk& destinationChunk = destination.GetOrCreateWritableChunk();
        const size_t destinationRow = destinationChunk.GetEntityCount();
        const auto& destinationColumns = destination.GetLayout().m_components;

        // 移行先rowにEntityを構築する。失敗した場合は移行元を変更せずに終了する
        if (destinationChunk.ConstructEntityCopy(destinationRow, *sourceEntity) == nullptr)
            return false;

        // 不足分の構築が成功するまで移行元とSlotを変更しない
        size_t processedColumns = 0;
        try
        {
            for (; processedColumns < destinationColumns.size(); ++processedColumns)
            {
                const auto& column = destinationColumns[processedColumns];
                if (sourceArchetype->FindColumn(column.m_type) < sourceColumns.size())
                    continue;

                // 履歴から復元する列を先にコピーし、成功するまで移行元は保持する
                const auto snapshot = std::ranges::find(snapshots, column.m_type, &ComponentSnapshot::m_type);
                if (snapshot == snapshots.end())
                    destinationChunk.ConstructDefault(processedColumns, destinationRow);
                else
                    column.m_info->copyConstruct(destinationChunk.GetElement(processedColumns, destinationRow),
                        snapshot->m_value.get());
            }
        }
        catch (...)
        {
            // 失敗した列は未構築なので、それより前に構築できた不足分だけを破棄する
            while (processedColumns > 0)
            {
                const size_t column = --processedColumns;
                const ComponentTypeId destType = destinationColumns[column].m_type;

                if (sourceArchetype->FindColumn(destType) >= sourceColumns.size())
                    destinationChunk.DestroyComponent(column, destinationRow);
            }
            destinationChunk.DestroyEntity(destinationRow);
            return false;
        }

        // 以降のMoveと破棄はnoexceptなので、共通列を移してから移行元を片付ける
        for (size_t column = 0; column < sourceColumns.size(); ++column)
        {
            const ComponentTypeId type = sourceColumns[column].m_type;
            const size_t destinationColumn = destination.FindColumn(type);

            if (destinationColumn < destinationColumns.size())
                destinationChunk.MoveConstruct(destinationColumn, destinationRow,
                    *sourceChunk, column, sourceRow);

            sourceChunk->DestroyComponent(column, sourceRow);
        }

        // 移行完了後にSlotを更新し、元rowをSwap Removeする
        destinationChunk.CommitRow(destinationRow);
        slot.m_archetype = &destination;
        slot.m_chunk = &destinationChunk;
        slot.m_row = destinationRow;

        sourceChunk->DestroyEntity(sourceRow);
        RemoveRow(*sourceArchetype, *sourceChunk, sourceRow);
#if HESTIA_PROFILER_ENABLED
        --sourceArchetype->m_profileEntityCount;
        ++destination.m_profileEntityCount;
        if (sourceArchetype != &destination && Profiler::WantsEcsStats())
            ++m_profileMoveCount;
#endif

        // Component 着脱と Static 解除の双方を、移行成功後に一度だけ知らせる
        if (m_staticEntityChanged && (HasStaticTag(*sourceArchetype) || HasStaticTag(destination)))
            m_staticEntityChanged(m_staticEntityChangedContext, destinationChunk.GetEntity(destinationRow)->GetHandle());
        return true;
    }

    void ECSWorld::RemoveRow(Archetype& archetype, Chunk& chunk, size_t row) noexcept
    {
        const size_t lastRow = chunk.GetEntityCount() - 1;
        if (row != lastRow)
        {
            // 行順は維持せず末尾rowで穴を埋め、移動したEntityのSlotを更新する
            const Entity* lastEntity = chunk.GetEntity(lastRow);
            const EntityHandle movedHandle = lastEntity->GetHandle();
            *chunk.GetEntity(row) = *lastEntity;    // 移動

            for (size_t column = 0; column < chunk.GetLayout().m_components.size(); ++column)
            {
                chunk.MoveConstruct(column, row, chunk, column, lastRow);
                chunk.DestroyComponent(column, lastRow);
            }

            chunk.DestroyEntity(lastRow);
            EntitySlot* movedSlot = FindAliveSlot(movedHandle);
            assert(movedSlot != nullptr);
            movedSlot->m_chunk = &chunk;
            movedSlot->m_row = row;
        }

        archetype.RemoveLastRow(chunk);
    }

    void ECSWorld::FlushChanges()
    {
        if (m_pendingChanges.empty())
            return;

        ScopedFlag applyingChanges(m_isApplyingChanges);
        std::vector<ChangeRequest> changes;
        // 現在の要求列を固定し、後続要求と混ざらない形で順に反映する
        changes.swap(m_pendingChanges);

        // 生成取消を先に確定し、同じ予約HandleのCreateを無効にする
        for (const ChangeRequest& request : changes)
        {
            if (request.m_kind != ChangeKind::CancelCreate)
                continue;

            EntitySlot* slot = FindSlot(request.m_entity);
            // CancelCreateはPendingCreateのみに有効で、AliveやFreeは無視する
            if (slot != nullptr && slot->m_state == EntitySlotState::PendingCreate)
                ReleaseSlot(request.m_entity.m_index);
        }

        for (ChangeRequest& request : changes)
            ApplyChange(std::move(request));
    }

    void ECSWorld::FlushDestroy()
    {
        ScopedFlag applyingChanges(m_isApplyingChanges);

        // EndFrameで破棄予約を確定し、Component、row、Slotの順に解放する
        for (EntityHandle handle : m_pendingDestroy)
        {
            EntitySlot* slot = FindAliveSlot(handle);
            if (slot == nullptr)
                continue;

            Entity* entity = slot->m_chunk->GetEntity(slot->m_row);
            if (!entity->IsDestroy())
                continue;

            Chunk* chunk = slot->m_chunk;
            const size_t row = slot->m_row;

            // Componentの削除
            for (size_t column = 0; column < slot->m_archetype->GetLayout().m_components.size(); ++column)
                chunk->DestroyComponent(column, row);

            // Entityの削除
            chunk->DestroyEntity(row);
            auto start = std::chrono::high_resolution_clock::now();
            // rowをSwap Removeして、削除したEntityのSlotを解放する
            RemoveRow(*slot->m_archetype, *chunk, row);
#if HESTIA_PROFILER_ENABLED
            --slot->m_archetype->m_profileEntityCount;
            if (Profiler::WantsEcsStats())
                ++m_profileDestroyedCount;
#endif
            ReleaseSlot(handle.m_index);
        }

        m_pendingDestroy.clear();
    }

    void ECSWorld::Run(ECSProcessPhase phase)
    {
        if (!m_isInitialized || m_isRunningProcess || m_isApplyingChanges || m_isEndingFrame)
        {
            Logger::Error("ECSWorld::Run is unavailable in the current ECS state");
            return;
        }

        // 何も一致しないphaseでも、Run開始後のProcess追加は認めない
        m_acceptsProcessRegistration = false;

        // 同phaseのProcessを登録順に走らせ、各Process全体の終了後に変更queueを反映する
        for (const auto& process : m_processes)
        {
            if (process->GetPhase() != phase)
                continue;

            bool processFailed = false;

            // 例外を記録し、保留要求の反映後に現在のRunを中断する
            try
            {
                ScopedFlag runningProcess(m_isRunningProcess);
                HE_PROFILE_SCOPE(process->GetName());
                process->Run();
            }
            catch (...)
            {
                Logger::Error("ECS Process threw an exception");
                processFailed = true;
            }

            // Chunk間では構造を固定し、Process全体の終了後に要求を反映する
            FlushChanges();
            if (processFailed)
                return;
        }
    }

    std::vector<const Archetype*> ECSWorld::QueryArchetypes(std::span<const ComponentTypeId> required) const
    {
        std::vector<const Archetype*> matches;
        if (!m_isInitialized || m_isApplyingChanges)
            return matches;

        // Archetypeごとの署名を照合し、Entityの行には触れない
        for (const auto& [signature, archetype] : m_archetypes)
        {
            if (std::ranges::all_of(required, [&](ComponentTypeId type)
                { return std::ranges::binary_search(signature, type); }))
                matches.push_back(archetype.get());
        }
        return matches;
    }

    bool ECSWorld::ClearSceneEntities(void* context, void (*clearScripts)(void*))
    {
        if (!m_isInitialized || m_isRunningProcess || m_isApplyingChanges || m_isEndingFrame)
            return false;

        // 旧Entityを読める状態でScriptを終了し、その間の新規生成を禁止する
        ScopedFlag endingFrame(m_isEndingFrame);
        if (clearScripts)
            clearScripts(context);

        // Processが借用するArchetypeを維持し、旧SceneのChunkだけをまとめて解放する
        ScopedFlag applyingChanges(m_isApplyingChanges);
        m_pendingChanges.clear();
        m_pendingDestroy.clear();
        ClearEntitySearchResults();
        for (const auto& [signature, archetype] : m_archetypes)
        {
            archetype->m_activeChunk = nullptr;
            archetype->m_writableChunks.clear();
            archetype->m_chunks.clear();
        }

        // 新しい Scene の生成より前に、旧 World の差分を一括で無効化する
        if (m_staticEntityChanged)
            m_staticEntityChanged(m_staticEntityChangedContext, {});

        // Slotを残して世代を進め、次のSceneのEntityと旧Handleを区別する
        for (size_t index = 0; index < m_entitySlots.size(); ++index)
        {
            if (m_entitySlots[index].m_state != EntitySlotState::Free)
                ReleaseSlot(static_cast<uint32_t>(index));
        }
        return true;
    }

#if HESTIA_PROFILER_ENABLED
    void ECSWorld::SubmitProfileStats() const
    {
        // 構造変更がすべて反映された各Archetypeを1回ずつ参照し、Chunkの行は走査しない
        EcsStats stats;
        stats.m_createdCount = m_profileCreatedCount;
        stats.m_destroyedCount = m_profileDestroyedCount;
        stats.m_archetypeMoveCount = m_profileMoveCount;
        stats.m_archetypeCount = m_archetypes.size();
        stats.m_archetypes.reserve(stats.m_archetypeCount);
        for (const auto& [signature, archetype] : m_archetypes)
        {
            const auto& layout = archetype->GetLayout();
            const ArchetypeStats entry{ archetype->m_profileLabel, archetype->m_profileEntityCount,
                archetype->GetChunkCount(), layout.m_capacity, layout.m_byteSize };
            stats.m_entityCount += entry.m_entityCount;
            stats.m_chunkCount += entry.m_chunkCount;
            stats.m_chunkMemoryBytes += entry.GetMemoryBytes();
            stats.m_archetypes.push_back(entry);
        }
        Profiler::SubmitEcsStats(std::move(stats));
    }
#endif

    void ECSWorld::EndFrame(void (*beforeDestroy)(ECSWorld&, std::span<const EntityHandle>))
    {
        if (!m_isInitialized || m_isRunningProcess || m_isApplyingChanges || m_isEndingFrame)
        {
            Logger::Error("ECSWorld::EndFrame is unavailable in the current ECS state");
            return;
        }

        // Entityがない最初のフレームでも、実行開始後のProcess追加は認めない
        m_acceptsProcessRegistration = false;

        // 行が確定した後に外部の参照を外し、その後に破棄予約済みEntityの実体を解放する
        m_isEndingFrame = true;
        FlushChanges();
        if (beforeDestroy != nullptr && !m_pendingDestroy.empty())
            beforeDestroy(*this, m_pendingDestroy);
        FlushDestroy();
        m_isEndingFrame = false;

#if HESTIA_PROFILER_ENABLED
        if (Profiler::WantsEcsStats())
            SubmitProfileStats();
        m_profileCreatedCount = m_profileDestroyedCount = m_profileMoveCount = 0;
#endif
    }
}
