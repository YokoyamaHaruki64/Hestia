/*=============================================================================

 File   : RenderObjects.h
 Desc   : ECSが直接書き、レンダースレッドがそのまま読む描画対象の配列と、その行の番号を定義する。

------------------------------------------------------------------------------

 Date   : 2026/12/23
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _RENDER_OBJECTS_H_
#define _RENDER_OBJECTS_H_

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <utility>
#include <vector>

#include "API/AssetTypes.h"
#include "Graphics/BoundsSoA.h"
#include "Graphics/InstancePropertyBlock.h"

namespace Hestia
{
    class Material;
    struct Mesh;

    /// @brief 1 物体の Material の Handle を Slot 順に持つ。INLINE_COUNT 個までは確保しない
    class MaterialList
    {
    public:
        static constexpr std::uint32_t INLINE_COUNT = 5;

        /// @brief 個数を決め、書き込み先を返す
        std::span<AssetHandle<Material>> Resize(std::size_t count)
        {
            m_count = static_cast<std::uint32_t>(count);
            if (count <= INLINE_COUNT)
                return { m_inlined.data(), count };

            // 毎フレーム書いても確保し直さないよう、足りないときだけ広げる
            if (count > m_overflowCapacity)
            {
                m_overflow = std::make_unique<AssetHandle<Material>[]>(count);
                m_overflowCapacity = static_cast<std::uint16_t>(count);
            }
            return { m_overflow.get(), count };
        }

        /// @brief Slot の Handle。範囲外と未設定は無効な Handle
        AssetHandle<Material> Get(std::size_t slot) const
        {
            if (slot >= m_count)
                return {};
            return m_count <= INLINE_COUNT ? m_inlined[slot] : m_overflow[slot];
        }

        bool hasProperties = false;                     // RenderObjects::properties の同じ行に上書き値がある

    private:
        std::uint16_t m_overflowCapacity = 0;
        std::uint32_t m_count = 0;
        std::array<AssetHandle<Material>, INLINE_COUNT> m_inlined{};
        std::unique_ptr<AssetHandle<Material>[]> m_overflow;    // INLINE_COUNT を超える物体だけが全 Slot を置く
    };
    static_assert(sizeof(MaterialList) == 56);

    /// @brief 1 フレーム分の描画対象。添字はすべて renderId で、受け渡し枠ごとに 1 つ持つ
    /// @note メインが書き込み中の枠だけを書き、引き渡した後はレンダースレッドだけが読む。
    /// 空の行は bounds だけが空を表し、ほかの列の値は前のまま残る
    struct RenderObjects
    {
        BoundsSoA bounds;
        std::vector<Matrix4x4_SIMD> matrices;
        std::vector<AssetHandle<Mesh>> meshes;
        std::vector<MaterialList> materials;
        std::vector<std::vector<InstancePropertyOverride>> properties;

        std::uint32_t count = 0;                        // カリングの対象にする先頭からの行数。引き渡すときに決まる

        /// @brief 行を増やす。増えた行は空の行になる
        void Grow(std::size_t size)
        {
            if (size <= matrices.size())
                return;

            bounds.Resize(size);
            matrices.resize(size);
            meshes.resize(size);
            materials.resize(size);
            properties.resize(size);
        }
    };

    /// @brief 描画用の配列の行の番号を所有する。破棄で Graphics へ返す
    /// @note 移動で引き継ぎ、コピーは空になる。1 つの行を 2 つの物体が書かず、Editor の退避もできるようにするため
    class RenderId
    {
    public:
        RenderId() = default;
        RenderId(const RenderId&) noexcept {}
        RenderId(RenderId&& other) noexcept : m_value(std::exchange(other.m_value, UINT32_MAX)) {}
        RenderId& operator=(RenderId other) noexcept
        {
            std::swap(m_value, other.m_value);
            return *this;
        }
        ~RenderId();

        bool IsValid() const { return m_value != UINT32_MAX; }
        std::uint32_t Get() const { return m_value; }
        /// @brief 新しい番号を取る。複数のジョブから同時に呼べる
        /// @pre 番号を持っていない
        void Acquire();

    private:
        std::uint32_t m_value = UINT32_MAX;
    };

    /// @brief renderId を発行する。取得は複数のスレッドから同時に呼べる
    /// @note スレッドごとにまとめて取り置き、隣り合う行を別々のスレッドが書かないようにする
    class RenderIdAllocator
    {
    public:
        /// @brief スレッドの数だけ取り置きの場所を用意する。Main で呼ぶ
        void Prepare(std::uint32_t threadCount);
        std::uint32_t Acquire(std::uint32_t threadIndex);
        /// @brief 番号を返す。Main で、ジョブの外から呼ぶ
        void Release(std::uint32_t id);

        /// @brief 発行したことのある番号の終わり
        std::uint32_t GetEnd() const { return m_end; }
        /// @brief ownerCount 個の物体が全部取得しても足りる行数
        std::size_t GetCapacityFor(std::size_t ownerCount) const;

    private:
        static constexpr std::uint32_t STOCK_COUNT = 64;

        // 1 スレッド分の取り置き。後ろから渡す
        struct alignas(64) Stock
        {
            std::array<std::uint32_t, STOCK_COUNT> ids;
            std::uint32_t count = 0;
        };

        std::vector<Stock> m_stocks;                    // JobSystem::GetThreadIndex で引く
        std::mutex m_mutex;                             // ジョブどうしの Acquire から m_free と m_end を保護
        std::vector<std::uint32_t> m_free;              // 返却された番号
        std::uint32_t m_end = 0;                        // 次に新しく発行する番号
    };
}

#endif // _RENDER_OBJECTS_H_
