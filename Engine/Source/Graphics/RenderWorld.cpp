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

            result.nx[plane] = x / length;
            result.ny[plane] = y / length;
            result.nz[plane] = z / length;
            result.d[plane] = coefficient(3) / length;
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
        m_centerX[block].values[lane] = center.x;
        m_centerY[block].values[lane] = center.y;
        m_centerZ[block].values[lane] = center.z;
        m_extentX[block].values[lane] = extents.x;
        m_extentY[block].values[lane] = extents.y;
        m_extentZ[block].values[lane] = extents.z;
    }

    void BoundsSoA::SwapAndPop(std::size_t index)
    {
        // 末尾レーンの値を index へ写して件数だけを減らし、ブロックは解放しない
        const auto last = --m_size;
        for (auto* column : { &m_centerX, &m_centerY, &m_centerZ, &m_extentX, &m_extentY, &m_extentZ })
            (*column)[index / 4].values[index % 4] = (*column)[last / 4].values[last % 4];
    }

    void BoundsSoA::CullFrustum(const FrustumPlanes& frustum, std::vector<uint32_t>& outIndices) const
    {
        outIndices.clear();
        outIndices.reserve(m_size);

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
        for (size_t first = 0; first < m_size; first += 4)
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
        if (layout.stride > sizeof(worldMatrix))
        {
            std::memcpy(out + sizeof(worldMatrix),
                layout.defaultTemplate.data() + sizeof(worldMatrix),
                layout.stride - sizeof(worldMatrix));
        }

        for (const auto& field : layout.fields)
        {
            const auto entry = std::ranges::find(overrides, field.id, &InstancePropertyOverride::id);
            if (entry == overrides.end())
                continue;

            if (entry->value.index() == field.defaultValue.index() ||
                (std::holds_alternative<Vector4>(field.defaultValue) && std::holds_alternative<Color>(entry->value)))
                WriteInstanceField(out + field.offset, entry->value);
        }
    }

    void RenderWorld::UpsertStatic(EntityHandle entity, const DXMesh* mesh,
        std::vector<const DXMaterial*> subMeshMaterials,
        const Matrix4x4_SIMD& worldMatrix, std::span<const InstancePropertyOverride> overrides)
    {
        // 同一 index の新世代も既存の密な行を再利用し、旧世代の Remove と区別する
        if (entity.index >= m_staticSparse.size())
            m_staticSparse.resize(entity.index + 1, UINT32_MAX);
        auto& dense = m_staticSparse[entity.index];

        // ワールド AABB を求め、未登録なら各密配列の末尾へ追加、登録済みなら同じ行を更新する
        Vector3 center, extents;
        BoundsSoA::TransformBounds(mesh->boundsCenter, mesh->boundsExtents, worldMatrix, center, extents);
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
        // 上書きがなければ行列と既定値から作れるため、キャッシュを持たない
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
            cache.shader = material ? material->shader : nullptr;
            if (!cache.shader || cache.shader->GetInstanceLayout().fields.empty())
            {
                cache.bytes.clear();
                continue;
            }

            const auto& layout = cache.shader->GetInstanceLayout();
            cache.bytes.resize(layout.stride);
            PackInstance(cache.bytes.data(), layout, worldMatrix, overrides);
        }
    }

    void RenderWorld::RemoveStatic(EntityHandle entity)
    {
        if (entity.index >= m_staticSparse.size())
            return;
        // 同じ index を再利用した別世代の登録は削除しない
        const auto dense = m_staticSparse[entity.index];
        if (dense == UINT32_MAX || m_staticEntities[dense] != entity)
            return;

        // 末尾を移す場合だけ移動先の逆引きを更新する
        if (dense + 1 != StaticCount())
        {
            m_staticEntities[dense] = m_staticEntities.back();
            m_staticSparse[m_staticEntities[dense].index] = dense;
            m_staticMeshes[dense] = m_staticMeshes.back();
            m_staticMaterials[dense] = std::move(m_staticMaterials.back());
            m_staticWorldMatrices[dense] = m_staticWorldMatrices.back();
            m_staticOverrides[dense] = std::move(m_staticOverrides.back());
            m_staticSubMeshCaches[dense] = std::move(m_staticSubMeshCaches.back());
        }

        m_staticSparse[entity.index] = UINT32_MAX;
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
        BoundsSoA::TransformBounds(mesh->boundsCenter, mesh->boundsExtents, worldMatrix, center, extents);
        m_dynamicBounds.PushBack(center, extents);
        // overrides はコピーせず、フレームの提出列を借用したまま保持する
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

        // RenderItem へ渡すインスタンスデータの供給元。packed と overrides の一方だけを使う
        struct ResolvedInstance
        {
            const std::byte* packed = nullptr;
            std::span<const InstancePropertyOverride> overrides{};
        };

        // 1 オブジェクトの SubMesh を対象 Pass ごとに展開し、描画があれば行列を 1 つ積む
        const auto append = [&](const DXMesh* mesh, std::span<const DXMaterial* const> materials,
            const Matrix4x4_SIMD& worldMatrix, const auto& resolveInstance)
        {
            const auto firstItem = outItems.size();
            for (std::size_t index = 0; index < materials.size(); ++index)
            {
                // Editor での Shader 差し替えを同じ DXMaterial から反映する
                const auto* material = materials[index];
                if (!material || !material->shader)
                    continue;

                // 同じ SubMesh の複数 Pass で RenderItem とオブジェクト定数を共有する
                const auto item = outItems.size();
                for (const auto& pass : material->shader->GetPasses())
                {
                    if (pass.info.renderType != targetRenderType)
                        continue;

                    if (item == outItems.size())
                    {
                        const auto resolved = resolveInstance(index, *material->shader);
                        outItems.push_back({ mesh, material, material->shader, index, outWorldMatrices.size(),
                            resolved.packed, resolved.overrides });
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
                    if (cache.shader != &shader)
                    {
                        // Material の差し替えがあった SubMesh だけ再パックする
                        cache.shader = &shader;
                        const auto& layout = shader.GetInstanceLayout();
                        if (layout.fields.empty())
                            cache.bytes.clear();
                        else
                        {
                            cache.bytes.resize(layout.stride);
                            PackInstance(cache.bytes.data(), layout, worldMatrix, m_staticOverrides[index]);
                        }
                    }
                    return { cache.bytes.empty() ? nullptr : cache.bytes.data(), {} };
                });
        }

        // 同じ作業配列を Dynamic のカリングに再利用する
        m_dynamicBounds.CullFrustum(frustum, m_visibleIndices);
        for (const auto index : m_visibleIndices)
        {
            const auto& entry = m_dynamicEntries[index];
            append(entry.mesh, std::span(m_dynamicMaterials).subspan(entry.materialOffset, entry.materialCount),
                m_dynamicWorldMatrices[index], [&](std::size_t, const MaterialShader& shader) -> ResolvedInstance
                {
                    // Dynamic はカリング通過分のみ BindInstances で直接パックする
                    const auto overrides = (!shader.GetInstanceLayout().fields.empty() && !entry.overrides.empty())
                        ? entry.overrides : std::span<const InstancePropertyOverride>{};
                    return { nullptr, overrides };
                });
        }

        HE_PROFILE_SUBMIT_CULLING((CullingCounters{ m_staticBounds.Size(), staticVisible,
            m_dynamicBounds.Size(), m_visibleIndices.size() }));
    }
}
