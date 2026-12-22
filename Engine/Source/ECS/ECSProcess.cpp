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
#include "Job/JobSystem.h"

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
        if (m_parallel.grain != 0)
        {
            RunParallel();
            return;
        }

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
                m_invoke({ chunk, target.columnIndices, {} });
            }
        }
    }

    void ECSProcess::RunParallel()
    {
        // 直列と同じ走査順で空でないChunkを並べ、ジョブの番号と並びを直列の順に対応させる
        m_chunkTargets.clear();
        for (const ECSProcessArchetype& target : m_archetypes)
        {
            Archetype* archetype = target.archetype;
            for (size_t chunkIndex = 0; chunkIndex < archetype->GetChunkCount(); ++chunkIndex)
            {
                Chunk& chunk = archetype->GetChunk(chunkIndex);
                if (chunk.GetEntityCount() != 0)
                    m_chunkTargets.push_back({ &chunk, target.columnIndices });
            }
        }

        // Grain以下は分けても得がないため、1ジョブとして呼び出しスレッドで処理する
        const auto targetCount = static_cast<std::uint32_t>(m_chunkTargets.size());
        const std::uint32_t grain = m_parallel.grain;
        const std::uint32_t jobCount = targetCount <= grain ? 1 : (targetCount + grain - 1) / grain;

        // ジョブごとの出力を持つProcessは、直列で処理するときもジョブ1つ分を用意して転送する
        if (m_parallel.beginJobs)
            m_parallel.beginJobs(jobCount);

        if (jobCount == 1)
        {
            for (const ChunkTarget& target : m_chunkTargets)
                m_invoke({ *target.chunk, target.columns, {} });
        }
        else
        {
#if HESTIA_PROFILE_SCOPES
            const JobName name(m_name);
#else
            const JobName name(nullptr);
#endif
            // 範囲の先頭からジョブの番号が決まる。Mainも待つ間にジョブを処理する
            JobSystem::ParallelFor(name, 0, targetCount, grain, [this, grain, jobCount](std::uint32_t first, std::uint32_t last)
            {
                const ECSJobContext job{ first / grain, jobCount };
                for (std::uint32_t index = first; index < last; ++index)
                    m_invoke({ *m_chunkTargets[index].chunk, m_chunkTargets[index].columns, job });
            }).HelpWait();
        }

        // 全ジョブの書き込みが見えてから、ジョブの順に転送させる
        if (m_parallel.endJobs)
            m_parallel.endJobs();
    }
}
