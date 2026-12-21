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
        /// @brief 指定位置を末尾の AABB で置き換えて詰める
        void SwapAndPop(std::size_t index);
        std::size_t Size() const { return m_size; }

        /// @brief 境界に接する AABB を含む可視候補の添字で出力を置き換える
        void CullFrustum(const FrustumPlanes& frustum, std::vector<uint32_t>& outIndices) const;

        /// @brief [first, last) の範囲だけを判定し、可視候補の添字で出力を置き換える
        /// @pre first は 4 の倍数、last <= Size()
        void CullFrustum(const FrustumPlanes& frustum, std::size_t first, std::size_t last,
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

    /// @brief 収集の対象にする登録の範囲。Static と Dynamic の一方の [first, last)
    struct CollectRange
    {
        bool dynamic = false;
        std::size_t first = 0;                          // 4 の倍数
        std::size_t last = 0;
    };

    /// @brief GPU 資源を借用し、可視な SubMesh だけを Pass ごとに展開する
    /// @note レンダースレッド専有。資源を破棄する前に Clear する
    class RenderWorld
    {
    public:
        /// @brief 同じ Entity の値を更新する。Slot 再利用時は旧世代を置換する
        /// @param boundsCenter, boundsExtents ECS 側で計算済みのワールド AABB
        /// @pre entity は有効、mesh は非 null、Material は SubMesh 順
        void UpsertStatic(EntityHandle entity, const DXMesh* mesh,
            std::vector<const DXMaterial*> subMeshMaterials, const Matrix4x4_SIMD& worldMatrix,
            const Vector3& boundsCenter, const Vector3& boundsExtents,
            std::span<const InstancePropertyOverride> overrides = {});
        /// @brief 登録済みの同一世代だけを削除する
        void RemoveStatic(EntityHandle entity);
        /// @brief Scene の永続データを破棄する
        void ClearStatic();

        /// @brief 前フレームの Dynamic を空にして領域を予約する
        void BeginDynamicFrame(std::size_t estimatedCount, std::size_t estimatedMaterialCount);
        /// @brief 今フレームの行列、ワールド AABB、SubMesh 順の Material 参照をコピーする
        /// @pre mesh は非 null
        /// @note overrides は ClearDynamic または次の BeginDynamicFrame まで有効な領域を参照する
        void PushDynamic(const DXMesh* mesh, std::span<const DXMaterial* const> subMeshMaterials,
            const Matrix4x4_SIMD& worldMatrix, const Vector3& boundsCenter, const Vector3& boundsExtents,
            std::span<const InstancePropertyOverride> overrides = {});
        /// @brief Dynamic のみを破棄する
        void ClearDynamic();

        /// @brief 指定レイアウトの 1 インスタンス分を指定領域へパックする
        static void PackInstance(std::byte* out, const InstanceLayout& layout, const Matrix4x4_SIMD& worldMatrix,
            std::span<const InstancePropertyOverride> overrides);

        /// @brief Material の Shader が差し替わった Static の SubMesh だけ、インスタンスデータを詰め直す
        /// @note Frame Setup で、差し替えがあったフレームだけ呼ぶ。CollectVisible は詰め直さない
        void RefreshStaticInstances();

        /// @brief 指定視錐台と Pass に対応する密な描画列で出力を置き換える。Static、Dynamic の順に並べる
        /// @return 判定した候補と可視の件数
        /// @note RenderWorld は書き換えない。作業配列も含めて out だけに書くため、別の out なら同時に呼べる
        CullingCounters CollectVisible(const FrustumPlanes& frustum, RenderType targetRenderType, VisibleSet& out) const;

        /// @brief range の登録だけを対象に、密な描画列で出力を置き換える
        /// @return range の中で判定した候補と可視の件数
        CullingCounters CollectVisible(const FrustumPlanes& frustum, RenderType targetRenderType,
            const CollectRange& range, VisibleSet& out) const;

        std::size_t StaticCount() const { return m_staticBounds.Size(); }
        std::size_t DynamicCount() const { return m_dynamicBounds.Size(); }
        /// @brief 全登録を破棄する
        void Clear();

    private:
        // 上書き値を持つ Static の SubMesh ごとに、パック済みのインスタンスデータを保持する
        struct StaticSubMeshCache
        {
            const MaterialShader* shader = nullptr;     // パック時のレイアウトの元。Material の Shader 差し替えを検出する
            std::vector<std::byte> bytes;               // 空はインスタンス用フィールドなし
        };

        // 今フレームの Dynamic 1 件。Material は m_dynamicMaterials の範囲で表す
        struct DynamicEntry
        {
            const DXMesh* mesh;                         // DX12Resources から借用
            std::size_t materialOffset;
            std::size_t materialCount;
            std::span<const InstancePropertyOverride> overrides{}; // フレームの提出列を借用する
        };

        // range の可視物を out の末尾へ足し、件数を counters へ加える
        void AppendVisible(const FrustumPlanes& frustum, RenderType targetRenderType, const CollectRange& range,
            VisibleSet& out, CullingCounters& counters) const;

        // Static は以下の密配列を同じ添字で対応させ、削除時は末尾と入れ替えて詰める
        BoundsSoA m_staticBounds;
        std::vector<uint32_t> m_staticSparse;           // Entity の index から密配列の添字への逆引き。UINT32_MAX は未登録
        std::vector<EntityHandle> m_staticEntities;     // 世代の照合と、末尾移動時の逆引き更新に使う
        std::vector<const DXMesh*> m_staticMeshes;      // DX12Resources から借用
        std::vector<std::vector<const DXMaterial*>> m_staticMaterials; // SubMesh 順
        std::vector<Matrix4x4_SIMD> m_staticWorldMatrices;
        std::vector<std::vector<InstancePropertyOverride>> m_staticOverrides; // 上書き値のコピー。Shader 差し替え時の再パックに使う
        std::vector<std::vector<StaticSubMeshCache>> m_staticSubMeshCaches; // 上書きがない個体は空。Shader の差し替えは RefreshStaticInstances で詰め直す

        // Dynamic は BeginDynamicFrame で毎フレーム作り直す
        BoundsSoA m_dynamicBounds;
        std::vector<DynamicEntry> m_dynamicEntries;
        std::vector<const DXMaterial*> m_dynamicMaterials; // 全 Dynamic の Material を SubMesh 順に連結した列
        std::vector<Matrix4x4_SIMD> m_dynamicWorldMatrices;
    };
}

#endif // _RENDER_WORLD_H_
