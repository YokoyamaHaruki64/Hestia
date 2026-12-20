/*=============================================================================

 File   : ECSProcess.cpp
 Desc   : 条件に合うArchetypeのChunkを順次実行する。

------------------------------------------------------------------------------

 Date   : 2026/10/16
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "ECS/ECSProcess.h"

#include <algorithm>
#include <cassert>

#include "ECS/Archetype.h"

namespace Hestia
{
    bool ECSProcess::CanExecute(const Archetype& archetype) const noexcept
    {
        const auto& types = archetype.GetSignature().types;
        return std::ranges::all_of(m_requirements, [&types](const ECSProcessComponent& requirement)
        {
            const bool contains = std::ranges::binary_search(types, requirement.type);
            return requirement.access == ECSComponentAccess::Without ? !contains : contains;
        });
    }

    bool ECSProcess::IsIncludedIn(const Archetype& archetype) const noexcept
    {
        // 所属を空で指定した内部 Process にはどの Entity も属さず、着脱の共有判定にも加わらない
        if (m_components.empty())
            return false;

        const auto& types = archetype.GetSignature().types;
        return std::ranges::all_of(m_components, [&types](ComponentTypeId type)
        {
            return std::ranges::binary_search(types, type);
        });
    }

    void ECSProcess::RegisterArchetype(Archetype& archetype)
    {
        // 列を借用する引数だけに列番号を解決し、フィルタを含むRun引数順で保持する
        ECSProcessArchetype target;
        target.archetype = &archetype;
        target.columnIndices.reserve(m_requirements.size());
        for (const auto& requirement : m_requirements)
        {
            if (requirement.access == ECSComponentAccess::With ||
                requirement.access == ECSComponentAccess::Without)
            {
                target.columnIndices.push_back(0);
                continue;
            }

            const size_t column = archetype.FindColumn(requirement.type);
            assert(column < archetype.GetLayout().components.size());
            target.columnIndices.push_back(column);
        }

        m_archetypes.push_back(std::move(target));
    }

    void ECSProcess::Run()
    {
        // ArchetypeごとにChunkを順次処理する
        for (const ECSProcessArchetype& target : m_archetypes)
        {
            Archetype* archetype = target.archetype;
            for (size_t chunkIndex = 0; chunkIndex < archetype->GetChunkCount(); ++chunkIndex)
            {
                Chunk& chunk = archetype->GetChunk(chunkIndex);
                if (chunk.GetEntityCount() == 0)
                    continue;

                // Chunk単位の実行
                m_invoke(chunk, target.columnIndices);
            }
        }
    }
}
