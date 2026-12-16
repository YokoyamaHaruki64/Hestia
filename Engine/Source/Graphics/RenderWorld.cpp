/*=============================================================================

 File   : RenderWorld.cpp
 Desc   : ワールド AABB の SIMD カリングと描画列への展開を行う。

------------------------------------------------------------------------------

 Date   : 2026/12/16
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Graphics/RenderWorld.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <immintrin.h>

#include "Asset/MaterialShader.h"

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

            result.m_nx[plane] = x / length;
            result.m_ny[plane] = y / length;
            result.m_nz[plane] = z / length;
            result.m_d[plane] = coefficient(3) / length;
        }
        return result;
    }

    void BoundsSoA::TransformBounds(const Vector3& localCenter, const Vector3& localExtents,
        const Matrix4x4_SIMD& worldMatrix, Vector3& outWorldCenter, Vector3& outWorldExtents)
    {
        // 中心は平行移動を含めて変換し、半幅は各軸の寄与の絶対値を合計する
        const auto center = [&](std::size_t axis)
        {
            return localCenter.x * worldMatrix[0][axis] + localCenter.y * worldMatrix[1][axis] +
                localCenter.z * worldMatrix[2][axis] + worldMatrix[3][axis];
        };
        const auto extent = [&](std::size_t axis)
        {
            return localExtents.x * std::abs(worldMatrix[0][axis]) +
                localExtents.y * std::abs(worldMatrix[1][axis]) + localExtents.z * std::abs(worldMatrix[2][axis]);
        };
        outWorldCenter = { center(0), center(1), center(2) };
        outWorldExtents = { extent(0), extent(1), extent(2) };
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
        m_centerX[block].m_values[lane] = center.x;
        m_centerY[block].m_values[lane] = center.y;
        m_centerZ[block].m_values[lane] = center.z;
        m_extentX[block].m_values[lane] = extents.x;
        m_extentY[block].m_values[lane] = extents.y;
        m_extentZ[block].m_values[lane] = extents.z;
    }

    void BoundsSoA::SwapAndPop(std::size_t index)
    {
        const auto last = --m_size;
        for (auto* column : { &m_centerX, &m_centerY, &m_centerZ, &m_extentX, &m_extentY, &m_extentZ })
            (*column)[index / 4].m_values[index % 4] = (*column)[last / 4].m_values[last % 4];
    }

    void BoundsSoA::CullFrustum(const FrustumPlanes& frustum, std::vector<uint32_t>& outIndices) const
    {
        outIndices.clear();
        outIndices.reserve(m_size);
        for (std::size_t first = 0; first < m_size; first += 4)
        {
            // 同じ 4 体を 6 平面で判定する。1 平面でも完全に外なら除外する
            const auto block = first / 4;
            const auto cx = _mm_load_ps(m_centerX[block].m_values);
            const auto cy = _mm_load_ps(m_centerY[block].m_values);
            const auto cz = _mm_load_ps(m_centerZ[block].m_values);
            const auto ex = _mm_load_ps(m_extentX[block].m_values);
            const auto ey = _mm_load_ps(m_extentY[block].m_values);
            const auto ez = _mm_load_ps(m_extentZ[block].m_values);
            unsigned mask = 0xf;
            for (std::size_t plane = 0; plane < 6 && mask; ++plane)
            {
                // 中心の符号付き距離と、法線に投影した半幅で接触を残す
                const float x = frustum.m_nx[plane];
                const float y = frustum.m_ny[plane];
                const float z = frustum.m_nz[plane];
                auto distance = _mm_add_ps(_mm_mul_ps(cx, _mm_set1_ps(x)), _mm_mul_ps(cy, _mm_set1_ps(y)));
                distance = _mm_add_ps(distance, _mm_mul_ps(cz, _mm_set1_ps(z)));
                distance = _mm_add_ps(distance, _mm_set1_ps(frustum.m_d[plane]));
                auto radius = _mm_add_ps(_mm_mul_ps(ex, _mm_set1_ps(std::abs(x))),
                    _mm_mul_ps(ey, _mm_set1_ps(std::abs(y))));
                radius = _mm_add_ps(radius, _mm_mul_ps(ez, _mm_set1_ps(std::abs(z))));
                mask &= _mm_movemask_ps(_mm_cmpge_ps(_mm_add_ps(distance, radius), _mm_setzero_ps()));
            }

            // 末尾の未使用レーンは前回の座標を保持しているため必ず落とす
            const auto remain = m_size - first;
            if (remain < 4)
                mask &= (1u << remain) - 1u;
            while (mask)
            {
                outIndices.push_back(static_cast<uint32_t>(first + std::countr_zero(mask)));
                mask &= mask - 1;
            }
        }
    }

    void RenderWorld::UpsertStatic(EntityHandle entity, const DXMesh* mesh,
        std::vector<const DXMaterial*> subMeshMaterials,
        const Matrix4x4_SIMD& worldMatrix, const Vector4& instanceColor)
    {
        // 同一 index の新世代も既存の密な行を再利用し、旧世代の Remove と区別する
        if (entity.m_index >= m_staticSparse.size())
            m_staticSparse.resize(entity.m_index + 1, UINT32_MAX);
        auto& dense = m_staticSparse[entity.m_index];

        Vector3 center, extents;
        BoundsSoA::TransformBounds(mesh->m_boundsCenter, mesh->m_boundsExtents, worldMatrix, center, extents);
        if (dense == UINT32_MAX)
        {
            dense = static_cast<uint32_t>(StaticCount());
            m_staticBounds.PushBack(center, extents);
            m_staticEntities.push_back(entity);
            m_staticMeshes.push_back(mesh);
            m_staticMaterials.push_back(std::move(subMeshMaterials));
            m_staticTransforms.push_back({ worldMatrix, instanceColor });
            return;
        }

        // 既存の行では他の Entity の添字を維持する
        m_staticBounds.Set(dense, center, extents);
        m_staticEntities[dense] = entity;
        m_staticMeshes[dense] = mesh;
        m_staticMaterials[dense] = std::move(subMeshMaterials);
        m_staticTransforms[dense] = { worldMatrix, instanceColor };
    }

    void RenderWorld::RemoveStatic(EntityHandle entity)
    {
        if (entity.m_index >= m_staticSparse.size())
            return;
        const auto dense = m_staticSparse[entity.m_index];
        if (dense == UINT32_MAX || m_staticEntities[dense] != entity)
            return;

        // 末尾を移す場合だけ移動先の逆引きを更新する
        if (dense + 1 != StaticCount())
        {
            m_staticEntities[dense] = m_staticEntities.back();
            m_staticSparse[m_staticEntities[dense].m_index] = dense;
            m_staticMeshes[dense] = m_staticMeshes.back();
            m_staticMaterials[dense] = std::move(m_staticMaterials.back());
            m_staticTransforms[dense] = m_staticTransforms.back();
        }

        m_staticSparse[entity.m_index] = UINT32_MAX;
        m_staticBounds.SwapAndPop(dense);
        m_staticEntities.pop_back();
        m_staticMeshes.pop_back();
        m_staticMaterials.pop_back();
        m_staticTransforms.pop_back();
    }

    void RenderWorld::ClearStatic()
    {
        m_staticSparse.clear();
        m_staticBounds.Clear();
        m_staticEntities.clear();
        m_staticMeshes.clear();
        m_staticMaterials.clear();
        m_staticTransforms.clear();
    }

    void RenderWorld::BeginDynamicFrame(std::size_t estimatedCount, std::size_t estimatedMaterialCount)
    {
        // 前フレームの領域を使い回し、不足分を提出数から見積もる
        ClearDynamic();
        m_dynamicBounds.Reserve(estimatedCount);
        m_dynamicEntries.reserve(estimatedCount);
        m_dynamicTransforms.reserve(estimatedCount);
        m_dynamicMaterials.reserve(estimatedMaterialCount);
    }

    void RenderWorld::PushDynamic(const DXMesh* mesh, std::span<const DXMaterial* const> subMeshMaterials,
        const Matrix4x4_SIMD& worldMatrix, const Vector4& instanceColor)
    {
        // ビューを切り替えても AABB と Material の再解決は不要
        Vector3 center, extents;
        BoundsSoA::TransformBounds(mesh->m_boundsCenter, mesh->m_boundsExtents, worldMatrix, center, extents);
        m_dynamicBounds.PushBack(center, extents);
        m_dynamicEntries.push_back({ mesh, m_dynamicMaterials.size(), subMeshMaterials.size() });
        m_dynamicMaterials.insert(m_dynamicMaterials.end(), subMeshMaterials.begin(), subMeshMaterials.end());
        m_dynamicTransforms.push_back({ worldMatrix, instanceColor });
    }

    void RenderWorld::ClearDynamic()
    {
        m_dynamicBounds.Clear();
        m_dynamicEntries.clear();
        m_dynamicMaterials.clear();
        m_dynamicTransforms.clear();
    }

    void RenderWorld::Clear()
    {
        ClearStatic();
        ClearDynamic();
        m_visibleIndices.clear();
    }

    void RenderWorld::CollectVisible(const FrustumPlanes& frustum, RenderType targetRenderType,
        std::vector<InstanceConstants>& outObjects, std::vector<RenderItem>& outItems,
        std::vector<DrawCommand>& outCommands) const
    {
        // 前のビューやカスケードの添字は引き継がない
        outObjects.clear();
        outItems.clear();
        outCommands.clear();

        const auto append = [&](const DXMesh* mesh, std::span<const DXMaterial* const> materials,
            const InstanceConstants& transform)
        {
            const auto firstItem = outItems.size();
            for (std::size_t index = 0; index < materials.size(); ++index)
            {
                // Editor での Shader 差し替えを同じ DXMaterial から反映する
                const auto* material = materials[index];
                if (!material || !material->m_shader)
                    continue;

                // 同じ SubMesh の複数 Pass で RenderItem とオブジェクト定数を共有する
                const auto item = outItems.size();
                for (const auto& pass : material->m_shader->GetPasses())
                {
                    if (pass.m_info.m_renderType != targetRenderType)
                        continue;

                    if (item == outItems.size())
                        outItems.push_back({ mesh, material, material->m_shader, index, outObjects.size() });
                    outCommands.push_back({ item, &pass });
                }
            }

            if (outItems.size() != firstItem)
                outObjects.push_back(transform);
        };

        // 可視な行だけから描画情報を読み出す
        m_staticBounds.CullFrustum(frustum, m_visibleIndices);
        for (const auto index : m_visibleIndices)
            append(m_staticMeshes[index], m_staticMaterials[index], m_staticTransforms[index]);

        m_dynamicBounds.CullFrustum(frustum, m_visibleIndices);
        for (const auto index : m_visibleIndices)
        {
            const auto& entry = m_dynamicEntries[index];
            append(entry.m_mesh, std::span(m_dynamicMaterials).subspan(entry.m_materialOffset, entry.m_materialCount),
                m_dynamicTransforms[index]);
        }
    }
}
