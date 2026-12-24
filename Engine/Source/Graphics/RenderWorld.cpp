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
#include <cassert>
#include <cstring>

#include "Asset/MaterialShader.h"
#include "Graphics/DX12Resources.h"

namespace Hestia
{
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
        std::vector<const DXMaterial*> subMeshMaterials, const Matrix4x4_SIMD& worldMatrix,
        const Vector3& boundsCenter, const Vector3& boundsExtents, std::span<const InstancePropertyOverride> overrides)
    {
        // 同一 index の新世代も既存の密な行を再利用し、旧世代の Remove と区別する
        if (entity.index >= m_staticSparse.size())
            m_staticSparse.resize(entity.index + 1, UINT32_MAX);
        auto& dense = m_staticSparse[entity.index];

        // 未登録なら各密配列の末尾へ追加、登録済みなら同じ行を更新する
        if (dense == UINT32_MAX)
        {
            dense = static_cast<uint32_t>(StaticCount());
            m_staticBounds.PushBack(boundsCenter, boundsExtents);
            m_staticEntities.push_back(entity);
            m_staticMeshes.push_back(mesh);
            m_staticMaterials.emplace_back();
            m_staticWorldMatrices.push_back(worldMatrix);
            m_staticOverrides.emplace_back();
            m_staticSubMeshCaches.emplace_back();
        }
        else
        {
            m_staticBounds.Set(dense, boundsCenter, boundsExtents);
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

    void RenderWorld::BeginDynamicFrame(const RenderObjects& objects, const DX12Resources& resources,
        const DXMaterial* missingMaterial)
    {
        m_objects = &objects;
        m_resources = &resources;
        m_missingMaterial = missingMaterial;
    }

    void RenderWorld::ClearDynamic()
    {
        m_objects = nullptr;
        m_resources = nullptr;
        m_missingMaterial = nullptr;
    }

    void RenderWorld::StorePreviousMatrices()
    {
        if (!m_objects)
            return;

        // 空の行は無効にし、次にその番号を使う物が前の物の行列を読まないようにする
        const auto count = m_objects->count;
        m_previousMatrices.resize(count);
        m_previousValid.resize(count);
        if (count > 0)
            std::memcpy(m_previousMatrices.data(), m_objects->matrices.data(), count * sizeof(Matrix4x4_SIMD));
        for (std::size_t row = 0; row < count; ++row)
            m_previousValid[row] = !m_objects->bounds.IsEmpty(row);
    }

    void RenderWorld::Clear()
    {
        ClearStatic();
        ClearDynamic();
    }

    void RenderWorld::RefreshStaticInstances()
    {
        // 上書き値を持つ個体だけキャッシュを持つので、それ以外は SubMesh を見ずに飛ばす
        for (std::size_t dense = 0; dense < m_staticSubMeshCaches.size(); ++dense)
        {
            auto& caches = m_staticSubMeshCaches[dense];
            for (std::size_t subMesh = 0; subMesh < caches.size(); ++subMesh)
            {
                // パック時の Shader と今の Shader が同じなら、レイアウトも同じなので詰め直さない
                const auto* material = m_staticMaterials[dense][subMesh];
                const auto* shader = material ? material->shader : nullptr;
                auto& cache = caches[subMesh];
                if (cache.shader == shader)
                    continue;

                cache.shader = shader;
                if (!shader || shader->GetInstanceLayout().fields.empty())
                {
                    cache.bytes.clear();
                    continue;
                }

                const auto& layout = shader->GetInstanceLayout();
                cache.bytes.resize(layout.stride);
                PackInstance(cache.bytes.data(), layout, m_staticWorldMatrices[dense], m_staticOverrides[dense]);
            }
        }
    }

    CullingCounters RenderWorld::CullFrustum(const CullView& view, VisibleSet& out) const
    {
        // 前のビューやカスケードの添字は引き継がず、Static、Dynamic の順に積む
        out.Clear();
        CullingCounters counters;
        AppendVisible(view, { false, 0, StaticCount() }, out, counters);
        AppendVisible(view, { true, 0, DynamicCount() }, out, counters);
        return counters;
    }

    CullingCounters RenderWorld::CullFrustum(const CullView& view, const CullRange& range, VisibleSet& out) const
    {
        out.Clear();
        CullingCounters counters;
        AppendVisible(view, range, out, counters);
        return counters;
    }

    void RenderWorld::AppendVisible(const CullView& view, const CullRange& range, VisibleSet& out,
        CullingCounters& counters) const
    {
        // Dynamic を借用していない間は、範囲が必ず空になる
        if (range.first == range.last)
            return;
        auto& visibleIndices = out.indices;

        // RenderItem へ渡すインスタンスデータの供給元。packed と overrides の一方だけを使う
        struct ResolvedInstance
        {
            const std::byte* packed = nullptr;
            std::span<const InstancePropertyOverride> overrides{};
        };

        // 1 オブジェクトの SubMesh を対象 Pass ごとに展開し、並べ替えのキーまで作る
        const auto append = [&](const DXMesh& mesh, const Matrix4x4_SIMD& world, const Matrix4x4_SIMD& previousWorld,
            const Vector3& center,
            const auto& resolveMaterial, const auto& resolveInstance)
        {
            for (std::size_t index = 0; index < mesh.subMeshes.size(); ++index)
            {
                // Editor での Shader 差し替えを同じ DXMaterial から反映する
                const DXMaterial* material = resolveMaterial(index);
                if (!material || !material->shader)
                    continue;

                const auto& shader = *material->shader;
                const auto passes = shader.GetPasses();
                const auto keyLow = SortKey::MakeLow(mesh.handleIndex, index, material->handleIndex);

                // 同じ SubMesh の複数 Pass で RenderItem を共有する
                const auto item = out.items.size();
                for (std::size_t passIndex = 0; passIndex < passes.size(); ++passIndex)
                {
                    const auto& pass = passes[passIndex];
                    if (pass.info.renderType != view.renderType)
                        continue;

                    if (item == out.items.size())
                    {
                        const auto resolved = resolveInstance(index, shader);
                        out.items.push_back({ &mesh, material, &shader, index, &world, resolved.packed, resolved.overrides,
                            &previousWorld });
                    }

                    // 影は RenderQueue で順番を変えないので 0 にして、同じ描画状態をまとめる
                    const bool shadow = view.renderType == RenderType::ShadowCaster;
                    const std::uint16_t queue = shadow ? 0 : pass.info.renderQueue;
                    if (queue <= static_cast<std::uint16_t>(RenderQueue::GeometryLast))
                    {
                        const auto high = SortKey::MakeOpaqueHigh(queue, shader.GetHandle().index, passIndex);
                        out.commands.push_back({ { high, keyLow }, &pass, item });
                        continue;
                    }

                    const auto& plane = view.depthPlane;
                    const float depth = center.x * plane.x + center.y * plane.y + center.z * plane.z + plane.w;
                    const auto high = SortKey::MakeTransparentHigh(queue, depth, passIndex);
                    out.transparentCommands.push_back({ { high, keyLow }, &pass, item });
                }
            }
        };

        // Dynamic は可視の行だけ、Handle から GPU の Mesh と Material を引く
        if (range.dynamic)
        {
            const auto& objects = *m_objects;
            objects.bounds.IntersectFrustum(view.frustum, range.first, range.last, visibleIndices);
            counters.dynamicCandidates += range.last - range.first;
            counters.dynamicVisible += visibleIndices.size();
            for (const auto row : visibleIndices)
            {
                const auto* mesh = m_resources->GetMesh(objects.meshes[row]);
                if (!mesh)
                    continue;

                const auto& materials = objects.materials[row];
                const auto& world = objects.matrices[row];
                const bool hasPrevious = row < m_previousValid.size() && m_previousValid[row] != 0;
                append(*mesh, world, hasPrevious ? m_previousMatrices[row] : world, objects.bounds.GetCenter(row),
                    [&](std::size_t subMesh)
                    {
                        // 未指定の Slot には代替 Material を割り当てる
                        const auto handle = materials.Get(mesh->subMeshes[subMesh].materialSlot);
                        return handle.IsValid() ? m_resources->GetMaterial(handle) : m_missingMaterial;
                    },
                    [&](std::size_t, const MaterialShader& shader) -> ResolvedInstance
                    {
                        // 上書き値は可視の行だけ BindInstances で詰める
                        if (!materials.hasProperties || shader.GetInstanceLayout().fields.empty())
                            return {};
                        return { nullptr, objects.properties[row] };
                    });
            }
            return;
        }

        // Static も同じく、可視な行だけから描画情報を読み出す
        m_staticBounds.IntersectFrustum(view.frustum, range.first, range.last, visibleIndices);
        counters.staticCandidates += range.last - range.first;
        counters.staticVisible += visibleIndices.size();
        for (const auto index : visibleIndices)
        {
            const auto& world = m_staticWorldMatrices[index];
            append(*m_staticMeshes[index], world, world, m_staticBounds.GetCenter(index),
                [&](std::size_t subMesh) { return m_staticMaterials[index][subMesh]; },
                [&](std::size_t subMesh, const MaterialShader& shader) -> ResolvedInstance
                {
                    // キャッシュは Frame Setup の RefreshStaticInstances で今の Shader に揃っている
                    const auto& caches = m_staticSubMeshCaches[index];
                    if (caches.empty())
                        return {};
                    const auto& cache = caches[subMesh];
                    assert(cache.shader == &shader);
                    return { cache.bytes.empty() ? nullptr : cache.bytes.data(), {} };
                });
        }
    }
}
