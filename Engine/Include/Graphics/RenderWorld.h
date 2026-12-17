/*=============================================================================

 File   : RenderWorld.h
 Desc   : ビューごとの可視判定とレンダースレッド専有の描画データを定義する。

------------------------------------------------------------------------------

 Date   : 2026/12/16
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _RENDER_WORLD_H_
#define _RENDER_WORLD_H_

#include "Graphics/IRenderPass.h"

namespace Hestia
{
    class DX12Backend;
    struct InstanceLayout;
    enum class RenderType;

    /// @brief 内側を正とする正規化平面。左、右、下、上、近、遠の順
    struct FrustumPlanes
    {
        std::array<float, 6> m_nx{};
        std::array<float, 6> m_ny{};
        std::array<float, 6> m_nz{};
        std::array<float, 6> m_d{};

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
        /// @brief 指定位置を末尾の AABB で置き換えて詰める
        void SwapAndPop(std::size_t index);
        std::size_t Size() const { return m_size; }

        /// @brief 境界に接する AABB を含む可視候補の添字で出力を置き換える
        void CullFrustum(const FrustumPlanes& frustum, std::vector<uint32_t>& outIndices) const;
        /// @brief 負のスケールやせん断を含むアフィン変換後の AABB を求める
        static void TransformBounds(const Vector3& localCenter, const Vector3& localExtents,
            const Matrix4x4_SIMD& worldMatrix, Vector3& outWorldCenter, Vector3& outWorldExtents);

    private:
        struct alignas(16) Block
        {
            float m_values[4]{};
        };

        std::size_t m_size = 0;
        std::vector<Block> m_centerX, m_centerY, m_centerZ;
        std::vector<Block> m_extentX, m_extentY, m_extentZ;
    };

    /// @brief GPU 資源を借用し、可視な SubMesh だけを Pass ごとに展開する
    /// @note レンダースレッド専有。資源を破棄する前に Clear する
    class RenderWorld
    {
    public:
        /// @brief 同じ Entity の値を更新する。Slot 再利用時は旧世代を置換する
        /// @pre entity は有効、mesh は非 null、Material は SubMesh 順
        void UpsertStatic(EntityHandle entity, const DXMesh* mesh,
            std::vector<const DXMaterial*> subMeshMaterials,
            const Matrix4x4_SIMD& worldMatrix, std::span<const InstancePropertyOverride> overrides = {});
        /// @brief 登録済みの同一世代だけを削除する
        void RemoveStatic(EntityHandle entity);
        /// @brief Scene の永続データを破棄する
        void ClearStatic();

        /// @brief 前フレームの Dynamic を空にして領域を予約する
        void BeginDynamicFrame(std::size_t estimatedCount, std::size_t estimatedMaterialCount);
        /// @brief 今フレームの行列と SubMesh 順の Material 参照をコピーする
        /// @pre mesh は非 null
        /// @note overrides は ClearDynamic または次の BeginDynamicFrame まで有効な領域を参照する
        void PushDynamic(const DXMesh* mesh, std::span<const DXMaterial* const> subMeshMaterials,
            const Matrix4x4_SIMD& worldMatrix, std::span<const InstancePropertyOverride> overrides = {});
        /// @brief Dynamic のみを破棄する
        void ClearDynamic();

        /// @brief 指定レイアウトの 1 インスタンス分を指定領域へパックする
        static void PackInstance(std::byte* out, const InstanceLayout& layout, const Matrix4x4_SIMD& worldMatrix,
            std::span<const InstancePropertyOverride> overrides);

        /// @brief 指定視錐台と Pass に対応する密な描画列で出力を置き換える
        void CollectVisible(const FrustumPlanes& frustum, RenderType targetRenderType,
            std::vector<Matrix4x4_SIMD>& outWorldMatrices, std::vector<RenderItem>& outItems,
            std::vector<DrawCommand>& outCommands) const;

        std::size_t StaticCount() const { return m_staticBounds.Size(); }
        std::size_t DynamicCount() const { return m_dynamicBounds.Size(); }
        /// @brief 全登録を破棄する
        void Clear();

    private:
        struct StaticSubMeshCache
        {
            const MaterialShader* m_shader = nullptr;
            std::vector<std::byte> m_bytes;
        };

        struct DynamicEntry
        {
            const DXMesh* m_mesh;
            std::size_t m_materialOffset;
            std::size_t m_materialCount;
            std::span<const InstancePropertyOverride> m_overrides{};
        };

        BoundsSoA m_staticBounds;
        std::vector<uint32_t> m_staticSparse;
        std::vector<EntityHandle> m_staticEntities;
        std::vector<const DXMesh*> m_staticMeshes;
        std::vector<std::vector<const DXMaterial*>> m_staticMaterials;
        std::vector<Matrix4x4_SIMD> m_staticWorldMatrices;
        std::vector<std::vector<InstancePropertyOverride>> m_staticOverrides;
        mutable std::vector<std::vector<StaticSubMeshCache>> m_staticSubMeshCaches;

        BoundsSoA m_dynamicBounds;
        std::vector<DynamicEntry> m_dynamicEntries;
        std::vector<const DXMaterial*> m_dynamicMaterials;
        std::vector<Matrix4x4_SIMD> m_dynamicWorldMatrices;

        // 同じスレッドから順次処理する全ビューとカスケードで再利用する
        mutable std::vector<uint32_t> m_visibleIndices;
    };
}

#endif // _RENDER_WORLD_H_
