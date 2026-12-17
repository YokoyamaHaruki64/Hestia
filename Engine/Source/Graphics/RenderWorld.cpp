/*=============================================================================

 File   : RenderWorld.cpp
 Desc   : ワールド AABB の SIMD カリングと描画列への展開を行う。

------------------------------------------------------------------------------

 Date   : 2026/12/16
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Profiler/Profiler.h"
#include "Graphics/RenderWorld.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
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

        // 見やすくするためのラムダ。インライン化される
        // あとでSIMD::Float4とかで操作作ってもいいな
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

        struct SIMDPlane
        {
            __m128 nx, ny, nz, d;
            __m128 absNx, absNy, absNz;
        };

        SIMDPlane planes[6];

        for (size_t i = 0; i < 6; ++i)
        {
            const float x = frustum.m_nx[i];
            const float y = frustum.m_ny[i];
            const float z = frustum.m_nz[i];

            planes[i] = {
                _mm_set1_ps(x),
                _mm_set1_ps(y),
                _mm_set1_ps(z),
                _mm_set1_ps(frustum.m_d[i]),

                _mm_set1_ps(Math::Abs(x)),
                _mm_set1_ps(Math::Abs(y)),
                _mm_set1_ps(Math::Abs(z))
            };
        }
        for (size_t first = 0; first < m_size; first += 4)
        {
            // 同じ 4 体を 6 平面で判定する。1 平面でも完全に外なら除外する
            const size_t block = first / 4;
            const auto cx = _mm_load_ps(m_centerX[block].m_values);
            const auto cy = _mm_load_ps(m_centerY[block].m_values);
            const auto cz = _mm_load_ps(m_centerZ[block].m_values);
            const auto ex = _mm_load_ps(m_extentX[block].m_values);
            const auto ey = _mm_load_ps(m_extentY[block].m_values);
            const auto ez = _mm_load_ps(m_extentZ[block].m_values);
            unsigned mask = 0b1111;

            for (size_t plane = 0; plane < 6 && mask; ++plane)
            {
                const auto& p = planes[plane];
                // 中心の符号付き距離と、法線に投影した半幅で接触を残す
                const float x = frustum.m_nx[plane];
                const float y = frustum.m_ny[plane];
                const float z = frustum.m_nz[plane];

                auto distance = Add(Mul(cx, p.nx), Mul(cy, p.ny));
                distance = Add(distance, Mul(cz, p.nz));
                distance = Add(distance, p.d);

                auto radius = Add(Mul(ex, p.absNx), Mul(ey, p.absNy));
                radius = Add(radius, Mul(ez, p.absNz));
                mask &= _mm_movemask_ps(_mm_cmpge_ps(Add(distance, radius), _mm_setzero_ps()));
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

    void RenderWorld::PackInstance(std::byte* out, const InstanceLayout& layout, const Matrix4x4_SIMD& worldMatrix,
        std::span<const InstancePropertyOverride> overrides)
    {
        // 先頭 64 バイトの重複コピーを避けつつ、一致する名前と数値型だけを上書きする。Color と float4 の表現は共通
        std::memcpy(out, &worldMatrix, sizeof(worldMatrix));
        if (layout.m_stride > sizeof(worldMatrix))
        {
            std::memcpy(out + sizeof(worldMatrix),
                layout.m_defaultTemplate.data() + sizeof(worldMatrix),
                layout.m_stride - sizeof(worldMatrix));
        }

        for (const auto& field : layout.m_fields)
        {
            const auto entry = std::ranges::find(overrides, field.m_id, &InstancePropertyOverride::m_id);
            if (entry == overrides.end())
                continue;

            if (entry->m_value.index() == field.m_defaultValue.index() ||
                (std::holds_alternative<Vector4>(field.m_defaultValue) && std::holds_alternative<Color>(entry->m_value)))
                WriteInstanceField(out + field.m_offset, entry->m_value);
        }
    }

    void RenderWorld::UpsertStatic(EntityHandle entity, const DXMesh* mesh,
        std::vector<const DXMaterial*> subMeshMaterials,
        const Matrix4x4_SIMD& worldMatrix, std::span<const InstancePropertyOverride> overrides)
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
            m_staticMaterials.emplace_back();
            m_staticWorldMatrices.push_back(worldMatrix);
            m_staticOverrides.emplace_back();
            m_staticSubMeshCaches.emplace_back();
        }
        else
        {
            m_staticBounds.Set(dense, center, extents);
            m_staticEntities[dense] = entity;
            m_staticMeshes[dense] = mesh;
            m_staticWorldMatrices[dense] = worldMatrix;
        }
        m_staticMaterials[dense] = std::move(subMeshMaterials);

        auto& stored = m_staticOverrides[dense];
        auto& caches = m_staticSubMeshCaches[dense];
        if (overrides.empty())
        {
            stored = {};
            caches = {};
            return;
        }

        // 上書きがある個体だけ、SubMesh ごとのレイアウトで完成データを作る
        stored.assign(overrides.begin(), overrides.end());
        caches.resize(m_staticMaterials[dense].size());
        for (std::size_t index = 0; index < caches.size(); ++index)
        {
            const auto* material = m_staticMaterials[dense][index];
            auto& cache = caches[index];
            cache.m_shader = material ? material->m_shader : nullptr;
            if (!cache.m_shader || cache.m_shader->GetInstanceLayout().m_fields.empty())
            {
                cache.m_bytes.clear();
                continue;
            }

            const auto& layout = cache.m_shader->GetInstanceLayout();
            cache.m_bytes.resize(layout.m_stride);
            PackInstance(cache.m_bytes.data(), layout, worldMatrix, overrides);
        }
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
            m_staticWorldMatrices[dense] = m_staticWorldMatrices.back();
            m_staticOverrides[dense] = std::move(m_staticOverrides.back());
            m_staticSubMeshCaches[dense] = std::move(m_staticSubMeshCaches.back());
        }

        m_staticSparse[entity.m_index] = UINT32_MAX;
        m_staticBounds.SwapAndPop(dense);
        m_staticEntities.pop_back();
        m_staticMeshes.pop_back();
        m_staticMaterials.pop_back();
        m_staticWorldMatrices.pop_back();
        m_staticOverrides.pop_back();
        m_staticSubMeshCaches.pop_back();
    }

    void RenderWorld::ClearStatic()
    {
        m_staticSparse.clear();
        m_staticBounds.Clear();
        m_staticEntities.clear();
        m_staticMeshes.clear();
        m_staticMaterials.clear();
        m_staticWorldMatrices.clear();
        m_staticOverrides.clear();
        m_staticSubMeshCaches.clear();
    }

    void RenderWorld::BeginDynamicFrame(std::size_t estimatedCount, std::size_t estimatedMaterialCount)
    {
        // 前フレームの領域を使い回し、不足分を提出数から見積もる
        ClearDynamic();
        m_dynamicBounds.Reserve(estimatedCount);
        m_dynamicEntries.reserve(estimatedCount);
        m_dynamicWorldMatrices.reserve(estimatedCount);
        m_dynamicMaterials.reserve(estimatedMaterialCount);
    }

    void RenderWorld::PushDynamic(const DXMesh* mesh, std::span<const DXMaterial* const> subMeshMaterials,
        const Matrix4x4_SIMD& worldMatrix, std::span<const InstancePropertyOverride> overrides)
    {
        // ビューを切り替えても AABB と Material の再解決は不要
        Vector3 center, extents;
        BoundsSoA::TransformBounds(mesh->m_boundsCenter, mesh->m_boundsExtents, worldMatrix, center, extents);
        m_dynamicBounds.PushBack(center, extents);
        m_dynamicEntries.push_back({ mesh, m_dynamicMaterials.size(), subMeshMaterials.size(), overrides });
        m_dynamicMaterials.insert(m_dynamicMaterials.end(), subMeshMaterials.begin(), subMeshMaterials.end());
        m_dynamicWorldMatrices.push_back(worldMatrix);
    }

    void RenderWorld::ClearDynamic()
    {
        m_dynamicBounds.Clear();
        m_dynamicEntries.clear();
        m_dynamicMaterials.clear();
        m_dynamicWorldMatrices.clear();
    }

    void RenderWorld::Clear()
    {
        ClearStatic();
        ClearDynamic();
        m_visibleIndices.clear();
    }

    void RenderWorld::CollectVisible(const FrustumPlanes& frustum, RenderType targetRenderType,
        std::vector<Matrix4x4_SIMD>& outWorldMatrices, std::vector<RenderItem>& outItems,
        std::vector<DrawCommand>& outCommands) const
    {
        // 前のビューやカスケードの添字は引き継がない
        outWorldMatrices.clear();
        outItems.clear();
        outCommands.clear();

        struct ResolvedInstance
        {
            const std::byte* m_packed = nullptr;
            std::span<const InstancePropertyOverride> m_overrides{};
        };

        const auto append = [&](const DXMesh* mesh, std::span<const DXMaterial* const> materials,
            const Matrix4x4_SIMD& worldMatrix, const auto& resolveInstance)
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
                    {
                        const auto resolved = resolveInstance(index, *material->m_shader);
                        outItems.push_back({ mesh, material, material->m_shader, index, outWorldMatrices.size(),
                            resolved.m_packed, resolved.m_overrides });
                    }
                    outCommands.push_back({ item, &pass });
                }
            }

            if (outItems.size() != firstItem)
                outWorldMatrices.push_back(worldMatrix);
        };

        // 可視な行だけから描画情報を読み出す
        m_staticBounds.CullFrustum(frustum, m_visibleIndices);
#if HESTIA_PROFILE_COUNTERS
        const auto staticVisible = m_visibleIndices.size();
#endif
        for (const auto index : m_visibleIndices)
        {
            const auto& worldMatrix = m_staticWorldMatrices[index];
            append(m_staticMeshes[index], m_staticMaterials[index], worldMatrix,
                [&](std::size_t subMesh, const MaterialShader& shader) -> ResolvedInstance
                {
                    auto& caches = m_staticSubMeshCaches[index];
                    if (caches.empty())
                        return {};
                    auto& cache = caches[subMesh];
                    if (cache.m_shader != &shader)
                    {
                        // Material の差し替えがあった SubMesh だけ再パックする
                        cache.m_shader = &shader;
                        const auto& layout = shader.GetInstanceLayout();
                        if (layout.m_fields.empty())
                            cache.m_bytes.clear();
                        else
                        {
                            cache.m_bytes.resize(layout.m_stride);
                            PackInstance(cache.m_bytes.data(), layout, worldMatrix, m_staticOverrides[index]);
                        }
                    }
                    return { cache.m_bytes.empty() ? nullptr : cache.m_bytes.data(), {} };
                });
        }

        m_dynamicBounds.CullFrustum(frustum, m_visibleIndices);
        for (const auto index : m_visibleIndices)
        {
            const auto& entry = m_dynamicEntries[index];
            append(entry.m_mesh, std::span(m_dynamicMaterials).subspan(entry.m_materialOffset, entry.m_materialCount),
                m_dynamicWorldMatrices[index], [&](std::size_t, const MaterialShader& shader) -> ResolvedInstance
                {
                    // Dynamic はカリング通過分のみ BindInstances で直接パックする
                    const auto overrides = (!shader.GetInstanceLayout().m_fields.empty() && !entry.m_overrides.empty())
                        ? entry.m_overrides : std::span<const InstancePropertyOverride>{};
                    return { nullptr, overrides };
                });
        }

        HE_PROFILE_SUBMIT_CULLING((CullingCounters{ m_staticBounds.Size(), staticVisible,
            m_dynamicBounds.Size(), m_visibleIndices.size() }));
    }
}
