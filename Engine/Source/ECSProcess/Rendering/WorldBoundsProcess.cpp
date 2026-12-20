/*=============================================================================

 File   : WorldBoundsProcess.cpp
 Desc   : MeshRenderer のワールド AABB を Transform の変化に合わせて更新する。

------------------------------------------------------------------------------

 Date   : 2026/12/20
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "ECSProcess/Rendering/WorldBoundsProcess.h"

#include <cassert>
#include <cmath>

#include "Asset/AssetData.h"
#include "ECS/ECSSystem.h"
#include "ECSComponents/Rendering/MeshRenderer.h"
#include "ECSComponents/Transform/TransformData.h"

namespace Hestia
{
    void WorldBoundsProcess::TransformBounds(const Vector3& localCenter, const Vector3& localExtents,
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

    void WorldBoundsProcess::UpdateBounds(const Matrix4x4_SIMD& worldMatrix, const TransformVersion& version,
        const MeshRenderer& renderer, WorldBounds& bounds)
    {
        // 通常フレームは世代と Mesh の比較だけで終わる
        if (bounds.transformVersion == version.value && bounds.sourceMesh == renderer.mesh)
            return;

        // Mesh の解除時は描画されないため、ゼロの AABB で十分
        if (renderer.mesh == nullptr)
        {
            bounds.center = {};
            bounds.extents = {};
        }
        else
            TransformBounds(renderer.mesh->boundsCenter, renderer.mesh->boundsExtents, worldMatrix,
                bounds.center, bounds.extents);

        bounds.transformVersion = version.value;
        bounds.sourceMesh = renderer.mesh;
    }

    void WorldBoundsProcess::Run(std::size_t count, const Entity* entities, Read<TransformCache> caches,
        Read<TransformVersion> versions, Read<MeshRenderer> renderers, Write<WorldBounds> bounds)
    {
        // 再 Active 化した Static が古い値を読まないよう、inactive も更新する
        for (std::size_t index = 0; index < count; ++index)
        {
            if (entities[index].IsDestroy())
                continue;

            UpdateBounds(caches[index].worldMatrix, versions[index], renderers[index], bounds[index]);
        }
    }

    const WorldBounds& WorldBoundsProcess::EnsureWorldBounds(EntityHandle entity)
    {
        // World 行列を先に確定させ、進んだ世代で比較する
        const auto worldMatrix = TransformProcess::GetWorldMatrix(entity);
        const auto* version = ECSSystem::GetComponent<TransformVersion>(entity);
        const auto* renderer = ECSSystem::GetComponent<MeshRenderer>(entity);
        auto* bounds = ECSSystem::GetComponent<WorldBounds>(entity);
        assert(version && renderer && bounds);

        UpdateBounds(worldMatrix, *version, *renderer, *bounds);
        return *bounds;
    }
}
