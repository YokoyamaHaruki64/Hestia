/*=============================================================================

 File   : World.cpp
 Desc   : Game 側からの Entity と Process の操作を Engine API に委譲する。

------------------------------------------------------------------------------

 Date   : 2026/11/13
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Runtime/World.h"

namespace HestiaGame
{
    namespace
    {
        // 同じスレッドで借りた検索結果を Game 側の配列へ写し、Engine の作業配列を解放する
        std::vector<Hestia::EntityHandle> TakeSearchResult(const Hestia::EntityAPI& api, Hestia::EntitySearchResult result)
        {
            std::vector<Hestia::EntityHandle> entities(result.data, result.data + result.size);
            api.ClearEntitySearchResults();
            return entities;
        }
    }

    const Hestia::EntityAPI* World::GetEntityAPI() noexcept
    {
        return s_runtime != nullptr ? s_runtime->GetEngineAPI().entity : nullptr;
    }

    Hestia::EntityHandle World::CreateEntity()
    {
        const auto* api = GetEntityAPI();
        return api != nullptr ? api->CreateEntity() : Hestia::EntityHandle{};
    }

    Hestia::EntityHandle World::Instantiate(const Prefab& prefab)
    {
        const auto* api = GetEntityAPI();
        return api != nullptr && api->Instantiate != nullptr ? api->Instantiate(Detail::AssetAccess::Handle(prefab)) : Hestia::EntityHandle{};
    }

    void World::DestroyEntity(Hestia::EntityHandle entity)
    {
        if (const auto* api = GetEntityAPI())
            api->DestroyEntity(entity);
    }

    bool World::IsActive(Hestia::EntityHandle entity)
    {
        const auto* api = GetEntityAPI();
        return api != nullptr && api->IsActive(entity);
    }

    bool World::SetActive(Hestia::EntityHandle entity, bool active)
    {
        const auto* api = GetEntityAPI();
        return api != nullptr && api->SetActive(entity, active);
    }

    bool World::SetName(Hestia::EntityHandle entity, std::string_view name)
    {
        const auto* api = GetEntityAPI();
        return api != nullptr && api->SetName(entity, name.data(), name.size());
    }

    bool World::SetTag(Hestia::EntityHandle entity, std::string_view tag)
    {
        const auto* api = GetEntityAPI();
        return api != nullptr && api->SetTag(entity, tag.data(), tag.size());
    }

    Hestia::EntityHandle World::FindFirstEntityByName(std::string_view name)
    {
        const auto* api = GetEntityAPI();
        return api != nullptr ? api->FindFirstEntityByName(name.data(), name.size()) : Hestia::EntityHandle{};
    }

    bool World::AddProcess(Hestia::ProcessHandle process, Hestia::EntityHandle entity)
    {
        const auto* api = GetEntityAPI();
        return api != nullptr && api->AddProcess(process, entity);
    }

    std::vector<Hestia::EntityHandle> World::FindEntitiesByTag(std::string_view tag)
    {
        const auto* api = GetEntityAPI();
        if (api == nullptr)
            return {};
        return TakeSearchResult(*api, api->FindEntitiesByTag(tag.data(), tag.size()));
    }

    std::vector<Hestia::EntityHandle> World::FindEntitiesWithProcess(
        Hestia::ProcessHandle process)
    {
        const auto* api = GetEntityAPI();
        if (api == nullptr)
            return {};
        return TakeSearchResult(*api, api->FindEntitiesWithProcess(process));
    }
}
