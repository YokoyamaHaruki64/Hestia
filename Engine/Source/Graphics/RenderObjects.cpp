/*=============================================================================

 File   : RenderObjects.cpp
 Desc   : 描画対象の行の番号の発行と返却を実装する。

------------------------------------------------------------------------------

 Date   : 2026/12/23
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Graphics/RenderObjects.h"

#include <algorithm>
#include <cassert>

#include "Graphics/GraphicsSystem.h"

namespace Hestia
{
    RenderId::~RenderId()
    {
        if (IsValid())
            GraphicsSystem::ReleaseRenderId(m_value);
    }

    void RenderId::Acquire()
    {
        assert(!IsValid());
        m_value = GraphicsSystem::AcquireRenderId();
    }

    void RenderIdAllocator::Prepare(std::uint32_t threadCount)
    {
        if (m_stocks.size() < threadCount)
            m_stocks.resize(threadCount);
    }

    std::size_t RenderIdAllocator::GetCapacityFor(std::size_t ownerCount) const
    {
        // 新しい番号は、返却された番号を使い切ってから発行する。そのとき残っているのは所有中と取り置きの番号だけになる
        return std::max<std::size_t>(m_end, ownerCount + m_stocks.size() * STOCK_COUNT);
    }

    std::uint32_t RenderIdAllocator::Acquire(std::uint32_t threadIndex)
    {
        auto& stock = m_stocks[threadIndex];
        if (stock.count == 0)
        {
            // 返却された番号を優先し、足りない分だけ新しく発行する。小さい番号から渡すよう逆順に積む
            std::lock_guard lock(m_mutex);
            for (std::uint32_t index = STOCK_COUNT; index-- > 0;)
            {
                if (m_free.empty())
                    stock.ids[index] = m_end++;
                else
                {
                    stock.ids[index] = m_free.back();
                    m_free.pop_back();
                }
            }
            stock.count = STOCK_COUNT;
        }
        return stock.ids[--stock.count];
    }

    void RenderIdAllocator::Release(std::uint32_t id)
    {
        m_free.push_back(id);

        // 所有中の番号がなくなったら、崩れた並びを引き継がないよう最初の状態に戻す
        if (m_free.size() + m_stocks.size() * STOCK_COUNT < m_end)
            return;
        std::size_t idle = m_free.size();
        for (const auto& stock : m_stocks)
            idle += stock.count;
        if (idle != m_end)
            return;

        m_free.clear();
        for (auto& stock : m_stocks)
            stock.count = 0;
        m_end = 0;
    }
}
