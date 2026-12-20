/*=============================================================================

 File   : Entity.h
 Desc   : Chunk内のEntityとWorld内部のSlotを定義する。

------------------------------------------------------------------------------

 Date   : 2026/10/16
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _ENTITY_H_
#define _ENTITY_H_

#include <cstddef>
#include <cstdint>

#include "API/EntityHandle.h"

namespace Hestia
{
    class ECSWorld;

    class Entity
    {
    public:
        Entity(EntityHandle handle, bool active) noexcept 
            : m_indexAndFlags(handle.index | (active ? ACTIVE_MASK : 0)),
              m_generation(handle.generation)
        {
        }
        Entity(const Entity&) noexcept = default;
        Entity& operator=(const Entity&) noexcept = default;

        /// @brief Entityの長期識別子を取得する。
        EntityHandle GetHandle() const noexcept { return { GetIndex(), m_generation }; }

        /// @brief Slot表で使用するindexを取得する。
        uint32_t GetIndex() const noexcept { return m_indexAndFlags & INDEX_MASK; }

        /// @brief activeかつ破棄予約されていないかを返す。
        bool IsActive() const noexcept { return (m_indexAndFlags & ACTIVE_MASK) != 0 && !IsDestroy(); }

        /// @brief Worldが破棄予約を設定したかを返す。
        bool IsDestroy() const noexcept { return (m_indexAndFlags & DESTROY_MASK) != 0; }

        /// @brief Active bitを直接変更する。
        /// @note Worldに所属するEntityの通常操作では通知も行うECSWorld::SetActiveを使う
        void SetActive(bool active) noexcept
        {
            if (active)
                m_indexAndFlags |= ACTIVE_MASK;
            else
                m_indexAndFlags &= ~ACTIVE_MASK;
        }

    private:
        friend class ECSWorld;
        friend class Chunk;

        // Chunkの未使用rowと破棄後のrowを埋める無効Entity
        Entity() noexcept = default;

        // 破棄予約bitを立てる。実体の解放はECSWorldのEndFrameで行う
        void MarkDestroy() noexcept
        {
            m_indexAndFlags |= DESTROY_MASK;
        }

        // 下位30bitがindex、上位bitがactiveと破棄予約
        uint32_t m_indexAndFlags = 0;
        // 0を無効値として使い、Slot解放時に更新する
        uint32_t m_generation = 0;

        static constexpr uint32_t INDEX_MASK = 0x3fffffffu;
        static constexpr uint32_t ACTIVE_MASK = 0x40000000u;
        static constexpr uint32_t DESTROY_MASK = 0x80000000u;

    };

    static_assert(sizeof(Entity) == sizeof(uint64_t));

    /// @brief Handle予約から実体破棄までのSlot状態
    enum class EntitySlotState
    {
        Free,           // Handleを割り当てていない
        PendingCreate,  // Handle予約済みで、Chunk内のEntityは未構築
        Alive,          // Chunk内にEntityとComponentが構築済み
    };

    class Archetype;
    class Chunk;

    struct EntitySlot
    {
        uint32_t generation = 1;                        // Slot解放ごとに進める。0は無効Handle用に飛ばす
        EntitySlotState state = EntitySlotState::Free;
        Archetype* archetype = nullptr;                 // 非所有。Aliveの間だけ有効
        Chunk* chunk = nullptr;                         // 非所有。Aliveの間だけ有効
        size_t row = 0;                                 // chunk内の行。Swap Removeで変わる
    };
}

#endif // _ENTITY_H_
