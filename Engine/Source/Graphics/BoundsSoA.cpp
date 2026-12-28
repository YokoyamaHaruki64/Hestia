/*=============================================================================

 File   : BoundsSoA.cpp
 Desc   : 視錐台の平面の抽出と、ワールドAABBの密配列の更新・判定を実装する。

------------------------------------------------------------------------------

 Date   : 2026/12/23
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Graphics/BoundsSoA.h"

#include <bit>
#include <cassert>
#include <cfloat>
#include <cmath>
#include <immintrin.h>

namespace Hestia
{
    FrustumPlanes FrustumPlanes::FromViewProjection(const Matrix4x4_SIMD& viewProjection)
    {
        // 行ベクトルなので列を合成する。Near だけは z >= 0 で w を含まない
        FrustumPlanes result;
        for (std::size_t plane = 0; plane < 6; ++plane)
        {
            const auto coefficient = [&](std::size_t row)
            {
                const float axis = viewProjection[row][plane / 2];
                if (plane == 4)
                    return axis;

                return viewProjection[row][3] + (plane % 2 == 0 ? axis : -axis);
            };

            // 遠平面が無限遠などで法線がゼロの平面は棄却に使わない
            const float x = coefficient(0);
            const float y = coefficient(1);
            const float z = coefficient(2);
            const float length = std::sqrt(x * x + y * y + z * z);
            if (length == 0.0f)
                continue;

            result.nx[plane] = x / length;
            result.ny[plane] = y / length;
            result.nz[plane] = z / length;
            result.d[plane] = coefficient(3) / length;
        }
        return result;
    }

    void BoundsSoA::Clear()
    {
        // 使用中の件数だけを戻し、確保済みブロックの再初期化を避ける
        m_size = 0;
    }

    void BoundsSoA::Reserve(std::size_t capacity)
    {
        const auto blocks = (capacity + 3) / 4;
        for (auto* column : { &m_centerX, &m_centerY, &m_centerZ, &m_extentX, &m_extentY, &m_extentZ })
            column->reserve(blocks);
    }

    void BoundsSoA::PushBack(const Vector3& center, const Vector3& extents)
    {
        // 途中まで使う末尾も 4 要素のロードが可能な状態にする
        if (m_size == m_centerX.size() * 4)
        {
            for (auto* column : { &m_centerX, &m_centerY, &m_centerZ, &m_extentX, &m_extentY, &m_extentZ })
                column->emplace_back();
        }

        Set(m_size++, center, extents);
    }

    void BoundsSoA::Set(std::size_t index, const Vector3& center, const Vector3& extents)
    {
        const auto block = index / 4;
        const auto lane = index % 4;
        m_centerX[block].values[lane] = center.x;
        m_centerY[block].values[lane] = center.y;
        m_centerZ[block].values[lane] = center.z;
        m_extentX[block].values[lane] = extents.x;
        m_extentY[block].values[lane] = extents.y;
        m_extentZ[block].values[lane] = extents.z;
    }

    void BoundsSoA::Resize(std::size_t size)
    {
        const auto first = m_size;
        for (auto* column : { &m_centerX, &m_centerY, &m_centerZ, &m_extentX, &m_extentY, &m_extentZ })
            column->resize((size + 3) / 4);
        m_size = size;

        for (auto index = first; index < size; ++index)
            SetEmpty(index);
    }

    void BoundsSoA::SetEmpty(std::size_t index)
    {
        // 無限大は法線の 0 との積が NaN になるため使わない
        Set(index, {}, { -FLT_MAX, -FLT_MAX, -FLT_MAX });
    }

    bool BoundsSoA::IsEmpty(std::size_t index) const
    {
        return m_extentX[index / 4].values[index % 4] < 0.0f;
    }

    Vector3 BoundsSoA::GetCenter(std::size_t index) const
    {
        const auto block = index / 4;
        const auto lane = index % 4;
        return { m_centerX[block].values[lane], m_centerY[block].values[lane], m_centerZ[block].values[lane] };
    }

    void BoundsSoA::SwapAndPop(std::size_t index)
    {
        // 末尾レーンの値を index へ写して件数だけを減らし、ブロックは解放しない
        const auto last = --m_size;
        for (auto* column : { &m_centerX, &m_centerY, &m_centerZ, &m_extentX, &m_extentY, &m_extentZ })
            (*column)[index / 4].values[index % 4] = (*column)[last / 4].values[last % 4];
    }

    void BoundsSoA::IntersectFrustum(const FrustumPlanes& frustum, std::vector<uint32_t>& outIndices) const
    {
        IntersectFrustum(frustum, 0, m_size, outIndices);
    }

    void BoundsSoA::IntersectFrustum(const FrustumPlanes& frustum, std::size_t begin, std::size_t end,
        std::vector<uint32_t>& outIndices) const
    {
        // 4 件単位のブロックを途中から読まないよう、範囲の先頭はブロック境界に揃っている
        assert(begin % 4 == 0 && end <= m_size);
        outIndices.clear();
        outIndices.reserve(end - begin);

        // 4 件同時の演算を式として読めるよう、SSE 命令を短い名前で包む
        const auto Add = [](__m128 a, __m128 b) {
            return _mm_add_ps(a, b);
            };

        const auto Mul = [](__m128 a, __m128 b) {
            return _mm_mul_ps(a, b);
            };

        const auto Dot3 = [&](
            __m128 ax, __m128 ay, __m128 az,
            __m128 bx, __m128 by, __m128 bz)
            {
                return Add(Add(Mul(ax, bx), Mul(ay, by)), Mul(az, bz));
            };

        // 1 平面分の係数を 4 レーンへ複製したもの
        struct SIMDPlane
        {
            __m128 nx, ny, nz, d;
            __m128 absNx, absNy, absNz;     // AABB の半幅を法線へ投影するための絶対値
        };

        SIMDPlane planes[6];

        // ループ内で作り直さないよう、6 平面分を先に用意する
        for (size_t i = 0; i < 6; ++i)
        {
            const float x = frustum.nx[i];
            const float y = frustum.ny[i];
            const float z = frustum.nz[i];

            planes[i] = {
                _mm_set1_ps(x),
                _mm_set1_ps(y),
                _mm_set1_ps(z),
                _mm_set1_ps(frustum.d[i]),

                _mm_set1_ps(Math::Abs(x)),
                _mm_set1_ps(Math::Abs(y)),
                _mm_set1_ps(Math::Abs(z))
            };
        }
        for (size_t first = begin; first < end; first += 4)
        {
            // 同じ 4 体を 6 平面で判定する。1 平面でも完全に外なら除外する
            const size_t block = first / 4;
            const auto cx = _mm_load_ps(m_centerX[block].values);
            const auto cy = _mm_load_ps(m_centerY[block].values);
            const auto cz = _mm_load_ps(m_centerZ[block].values);
            const auto ex = _mm_load_ps(m_extentX[block].values);
            const auto ey = _mm_load_ps(m_extentY[block].values);
            const auto ez = _mm_load_ps(m_extentZ[block].values);
            unsigned mask = 0b1111;

            for (size_t plane = 0; plane < 6 && mask; ++plane)
            {
                const auto& p = planes[plane];
                // 中心の符号付き距離と、法線に投影した半幅で接触を残す
                const auto distance = Add(Dot3(cx, cy, cz, p.nx, p.ny, p.nz), p.d);
                const auto radius = Dot3(ex, ey, ez, p.absNx, p.absNy, p.absNz);
                mask &= _mm_movemask_ps(_mm_cmpge_ps(Add(distance, radius), _mm_setzero_ps()));
            }

            // 範囲の外と末尾の未使用レーン（前回の座標を保持している）は必ず落とす
            const auto remain = end - first;
            if (remain < 4)
                mask &= (1u << remain) - 1u;
            while (mask)
            {
                outIndices.push_back(static_cast<uint32_t>(first + std::countr_zero(mask)));
                mask &= mask - 1;
            }
        }
    }
}
