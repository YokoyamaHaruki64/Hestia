/*=============================================================================

 File   : BoundsSoA.h
 Desc   : 視錐台と、4件ずつ判定するワールドAABBの密配列を定義する。

------------------------------------------------------------------------------

 Date   : 2026/12/23
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _BOUNDS_SOA_H_
#define _BOUNDS_SOA_H_

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "Utility/Include/Math/Matrix4x4_SIMD.h"
#include "Utility/Include/Math/Vector3.h"

namespace Hestia
{
    /// @brief 内側を正とする正規化平面。左、右、下、上、近、遠の順
    struct FrustumPlanes
    {
        std::array<float, 6> nx{};
        std::array<float, 6> ny{};
        std::array<float, 6> nz{};
        std::array<float, 6> d{};

        /// @brief 行ベクトル用の view * projection から深度 [0, 1] の平面を抽出する
        static FrustumPlanes FromViewProjection(const Matrix4x4_SIMD& viewProjection);
    };

    /// @brief 4 件ずつ並列に判定するワールド AABB の密配列
    class BoundsSoA
    {
    public:
        /// @brief 確保領域を再利用して空にする
        void Clear();
        /// @brief 指定件数分の領域を予約する
        void Reserve(std::size_t capacity);
        /// @brief ワールド AABB を末尾に追加する
        void PushBack(const Vector3& center, const Vector3& extents);
        /// @brief 既存の AABB を更新する
        void Set(std::size_t index, const Vector3& center, const Vector3& extents);
        /// @brief 件数を変える。増えた行は空の行になる
        void Resize(std::size_t size);
        /// @brief 視錐台に必ず入らない AABB にして、カリングで落とさせる
        void SetEmpty(std::size_t index);
        bool IsEmpty(std::size_t index) const;
        Vector3 GetCenter(std::size_t index) const;
        /// @brief 指定位置を末尾の AABB で置き換えて詰める
        void SwapAndPop(std::size_t index);
        std::size_t Size() const { return m_size; }

        /// @brief 境界に接する AABB を含む可視候補の添字で出力を置き換える
        void IntersectFrustum(const FrustumPlanes& frustum, std::vector<uint32_t>& outIndices) const;

        /// @brief [first, last) の範囲だけを判定し、可視候補の添字で出力を置き換える
        /// @pre first は 4 の倍数、last <= Size()
        void IntersectFrustum(const FrustumPlanes& frustum, std::size_t first, std::size_t last,
            std::vector<uint32_t>& outIndices) const;

    private:
        // SSE で 1 回にロードする 4 件分の同じ成分
        struct alignas(16) Block
        {
            float values[4]{};
        };

        std::size_t m_size = 0;                         // 有効な AABB の件数。末尾ブロックの余りレーンは無効
        std::vector<Block> m_centerX, m_centerY, m_centerZ;
        std::vector<Block> m_extentX, m_extentY, m_extentZ; // 中心からの半幅
    };
}

#endif // _BOUNDS_SOA_H_
