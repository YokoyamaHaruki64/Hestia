/*=============================================================================

 File   : Archetype.cpp
 Desc   : Component配置、容量計算、Chunk所有を実装する。

------------------------------------------------------------------------------

 Date   : 2026/10/16
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "ECS/Archetype.h"

#include <algorithm>
#include <cassert>
#include <limits>

#include "ECS/Chunk.h"
#include "Log/Logger.h"

namespace Hestia
{
    namespace
    {
        // valueをalignmentの倍数へ切り上げる。オーバーフロー時はfalse
        bool AlignUp(size_t value, size_t alignment, size_t& result) noexcept
        {
            const size_t remainder = value % alignment;
            if (remainder == 0)
            {
                result = value;
                return true;
            }

            const size_t padding = alignment - remainder;
            if (value > std::numeric_limits<size_t>::max() - padding)
                return false;

            result = value + padding;
            return true;
        }

        // Entity列と全SoA列をcapacity行分並べたときbyteSizeに収まるか
        bool Fits(size_t byteSize, size_t capacity,
            const ChunkLayout& layout) noexcept
        {
            if (capacity > std::numeric_limits<size_t>::max() / sizeof(Entity))
                return false;

            size_t end = capacity * sizeof(Entity);
            for (const ComponentLayout& component : layout.components)
            {
                size_t offset = 0;
                if (!AlignUp(end, component.info->alignment, offset))
                    return false;

                if (capacity > std::numeric_limits<size_t>::max() / component.info->size)
                    return false;

                const size_t bytes = capacity * component.info->size;
                if (offset > byteSize || bytes > byteSize - offset)
                    return false;

                end = offset + bytes;
            }

            return true;
        }
    }

    Archetype::Archetype(const ComponentRegistry& registry,
        ArchetypeSignature signature, size_t chunkByteSize)
        : m_registry(&registry),
          m_signature(std::move(signature))
    {
        if (chunkByteSize == 0 || m_signature.types.empty())
        {
            Logger::Error("Invalid Archetype layout settings");
            return;
        }

        // Signatureを正規化し、型の検索順序を統一する
        std::sort(m_signature.types.begin(), m_signature.types.end());
        if (std::adjacent_find(m_signature.types.begin(),
            m_signature.types.end()) != m_signature.types.end())
        {
            Logger::Error("Archetype contains duplicate ComponentTypeId");
            return;
        }

        m_layout.byteSize = chunkByteSize;
        m_layout.alignment = alignof(Entity);
        m_layout.components.reserve(m_signature.types.size());

        // Registryの型情報をLayoutへ並べ、Chunk全体で必要な最大アラインメントを求める
        for (ComponentTypeId type : m_signature.types)
        {
            const ComponentInfo* info = registry.GetInfo(type);
            if (info == nullptr || info->alignment == 0)
            {
                Logger::Error("Archetype contains an unknown ComponentTypeId");
                return;
            }

            // Tagは署名だけに残し、Chunkの列を割り当てない
            if (info->size == 0)
                continue;

            m_layout.components.push_back({ type, 0, info });
            m_layout.alignment = std::max(m_layout.alignment, info->alignment);
        }

        // Entity列と各SoA列のpaddingを含め、Chunkに収まる最大row数を探す
        // row数が増えるほど必要bytesも増えるため、Fitsの単調性を使って二分探索する
        size_t lower = 0;
        size_t upper = chunkByteSize / sizeof(Entity);
        while (lower < upper)
        {
            const size_t candidate = lower + (upper - lower + 1) / 2;
            if (Fits(chunkByteSize, candidate, m_layout))
                lower = candidate;
            else
                upper = candidate - 1;
        }

        if (lower == 0)
        {
            Logger::Error("Chunk layout cannot contain an Entity");
            return;
        }

        m_layout.capacity = lower;
        size_t end = lower * sizeof(Entity);

        // 決定したrow数で各SoA列の最終offsetを確定する
        for (ComponentLayout& component : m_layout.components)
        {
            if (!AlignUp(end, component.info->alignment, component.offset))
            {
                Logger::Error("Chunk layout overflow");
                return;
            }

            end = component.offset + lower * component.info->size;
        }

        m_isValid = true;
    }

    Chunk& Archetype::GetOrCreateWritableChunk()
    {
        assert(m_isValid);

        // ActiveChunkが存在し、空き行がある場合はそれを返す
        if (m_activeChunk != nullptr &&
            m_activeChunk->GetEntityCount() < m_activeChunk->GetCapacity())
            return *m_activeChunk;

        // ActiveChunkが満杯になった場合は、空き行を持つChunkを探す
        if (!m_writableChunks.empty())
        {
            // ActiveChunkを更新して返す
            m_activeChunk = m_writableChunks.back();
            m_writableChunks.pop_back();
            return *m_activeChunk;
        }

        // 行解放時に空き候補を確保なしで追加できるよう、所有Chunk数に合わせて容量を確保
        if (m_writableChunks.capacity() == m_chunks.size())
            m_writableChunks.reserve(m_chunks.size() * 2 + 1);

        m_chunks.push_back(std::make_unique<Chunk>(m_layout));
        m_activeChunk = m_chunks.back().get();
        return *m_activeChunk;
    }

    void Archetype::RemoveLastRow(Chunk& chunk) noexcept
    {
        const bool wasFull = chunk.GetEntityCount() == chunk.GetCapacity();
        chunk.RemoveLastRow();

        // 満杯から空きができたときだけ追加し、同じChunkを重複登録しない
        if (wasFull && &chunk != m_activeChunk)
        {
            assert(m_writableChunks.size() < m_writableChunks.capacity());
            m_writableChunks.push_back(&chunk);
        }
    }

    size_t Archetype::FindColumn(ComponentTypeId id) const noexcept
    {
        const auto it = std::lower_bound(m_layout.components.begin(),
            m_layout.components.end(), id,
            [](const ComponentLayout& component, ComponentTypeId value)
            {
                return component.type < value;
            });

        if (it == m_layout.components.end() || it->type != id)
            return m_layout.components.size();

        return static_cast<size_t>(it - m_layout.components.begin());
    }
}
