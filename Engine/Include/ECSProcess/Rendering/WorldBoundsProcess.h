/*=============================================================================

 File   : WorldBoundsProcess.h
 Desc   : MeshRenderer のワールド AABB を Transform の変化に合わせて更新する Process を定義する。

------------------------------------------------------------------------------

 Date   : 2026/12/20
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _WORLD_BOUNDS_PROCESS_H_
#define _WORLD_BOUNDS_PROCESS_H_

#include <cstddef>
#include <cstdint>

#include "ECS/ECSProcessExecution.h"
#include "ECSComponents/Rendering/RenderDirty.h"
#include "ECSComponents/Rendering/WorldBounds.h"

namespace Hestia
{
    class Entity;
    struct MeshRenderer;
    struct TransformCache;
    struct TransformVersion;

    class WorldBoundsProcess
    {
    public:
        // 内部 Process。所属を持たないため、MeshRenderer の着脱を妨げない
        using Components = ComponentList<>;

        // 登録時に渡す1ジョブあたりのChunk数。行ごとに自分の列だけを書くため並列にできる（仮の値）
        static constexpr std::uint32_t PARALLEL_GRAIN = 32;

        /// @brief Transform の世代か Mesh が変わった行だけワールド AABB を再計算する
        /// @note PreRender で TransformProcess の直後に実行する。Static / Dynamic、inactive も対象
        static void Run(std::size_t count, const Entity* entities, Read<TransformCache> caches,
            Read<TransformVersion> versions, Read<MeshRenderer> renderers, Write<WorldBounds> bounds,
            Write<RenderDirty> dirties);

        /// @brief World 行列を確定させてから、最新のワールド AABB を返す
        /// @pre entity は生存中で、MeshRenderer と WorldBounds を持つ
        /// @note 返す参照は次の ECS 構造変更まで有効
        static const WorldBounds& EnsureWorldBounds(EntityHandle entity);

        /// @brief 負のスケールやせん断を含むアフィン変換後の AABB を求める（Arvo 法）
        static void TransformBounds(const Vector3& localCenter, const Vector3& localExtents,
            const Matrix4x4_SIMD& worldMatrix, Vector3& outWorldCenter, Vector3& outWorldExtents);

    private:
        // 世代と Mesh が計算時から変わっていれば再計算する。Mesh がなければゼロにする
        static void UpdateBounds(const Matrix4x4_SIMD& worldMatrix, const TransformVersion& version,
            const MeshRenderer& renderer, WorldBounds& bounds, RenderDirty& dirty);
    };
}

#endif // _WORLD_BOUNDS_PROCESS_H_
