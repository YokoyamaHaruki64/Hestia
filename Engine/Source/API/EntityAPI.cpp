/*=============================================================================

 File   : EntityAPI.cpp
 Desc   : GameRuntime へ公開する Entity 操作を ECS に接続する。

------------------------------------------------------------------------------

 Date   : 2026/11/17
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "API/EntityAPI.h"
#include "ECS/ECSSystem.h"
#include "Serialize/EntitySnapshot.h"

namespace Hestia
{
    EntityAPI ECSSystem::CreateEntityAPI() noexcept
    {
        // 各操作はECSSystemが未生成なら失敗値を返し、文字列はポインタとバイト数から借用する
        return {
            .CreateEntity = &ECSSystem::CreateEntity,
            .DestroyEntity = &ECSSystem::DestroyEntity,
            .Exists = [](EntityHandle handle)
            {
                const Entity* entity = s_instance == nullptr ? nullptr : s_instance->m_world.GetEntity(handle);
                return entity != nullptr && !entity->IsDestroy();
            },
            .IsActive = [](EntityHandle handle)
            {
                const Entity* entity = s_instance == nullptr ? nullptr : s_instance->m_world.GetEntity(handle);
                return entity != nullptr && entity->IsActive();
            },
            .SetActive = &ECSSystem::SetActive,
            .SetName = [](EntityHandle handle, const char* name, size_t size)
            {
                if (s_instance == nullptr || (name == nullptr && size != 0))
                    return false;

                const auto view = size == 0 ? std::string_view{} : std::string_view(name, size);
                return s_instance->m_world.SetName(handle, view);
            },
            .SetTag = [](EntityHandle handle, const char* tag, size_t size)
            {
                if (s_instance == nullptr || (tag == nullptr && size != 0))
                    return false;

                const auto view = size == 0 ? std::string_view{} : std::string_view(tag, size);
                return s_instance->m_world.SetTag(handle, view);
            },
            .FindFirstEntityByName = [](const char* name, size_t size)
            {
                if (s_instance == nullptr || (name == nullptr && size != 0))
                    return EntityHandle{};

                const auto view = size == 0 ? std::string_view{} : std::string_view(name, size);
                return s_instance->m_world.FindFirstEntityByName(view);
            },
            .FindEntitiesByTag = [](const char* tag, size_t size)
            {
                if (s_instance == nullptr || (tag == nullptr && size != 0))
                    return EntitySearchResult{};

                const auto view = size == 0 ? std::string_view{} : std::string_view(tag, size);
                return s_instance->m_world.FindEntitiesByTag(view);
            },
            .AddProcess = [](ProcessHandle process, EntityHandle handle)
            {
                return s_instance != nullptr && s_instance->m_world.AddProcess(handle, s_instance->ResolveProcess(process));
            },
            .FindEntitiesWithProcess = [](ProcessHandle process)
            {
                return s_instance == nullptr ? EntitySearchResult{} :
                    s_instance->m_world.FindEntitiesWithProcess(s_instance->ResolveProcess(process));
            },
            .ClearEntitySearchResults = []
            {
                if (s_instance != nullptr)
                    s_instance->m_world.ClearEntitySearchResults();
            },
            .TryGetPendingDestroy = [](size_t index, EntityHandle* handle)
            {
                return s_instance != nullptr && handle != nullptr &&
                    s_instance->m_world.TryGetPendingDestroy(index, *handle);
            },
            .SetActiveChangedCallback = &ECSSystem::SetEntityActiveChangedCallback,
            .Instantiate = &EntitySnapshot::Instantiate,
        };
    }

    ECSProcessInvoke ECSSystem::ResolveProcess(ProcessHandle process) const noexcept
    {
        // ProcessHandleは登録順の添字なので、範囲外なら未登録としてnullptrを返す
        return process.index < m_world.m_processes.size() ?
            m_world.m_processes[process.index]->GetInvoke() : nullptr;
    }
}
