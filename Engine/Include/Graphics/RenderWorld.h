/*=============================================================================

 File   : RenderWorld.h
 Desc   : ビューごとの可視判定とレンダースレッド専有の描画データを定義する。

------------------------------------------------------------------------------

 Date   : 2026/12/16
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _RENDER_WORLD_H_
#define _RENDER_WORLD_H_

#include <memory>

#include "Graphics/BoundsSoA.h"
#include "Graphics/IRenderPass.h"
#include "Graphics/RenderObjects.h"

namespace Hestia
{
    class DX12Backend;
    class DX12Resources;
    struct InstanceLayout;
    enum class RenderType;

    /// @brief 1 回の収集の条件
    struct CullView
    {
        FrustumPlanes frustum;
        RenderType renderType{};
        // ワールド位置からカメラの奥行きを求める係数（xyz との内積 + w）。透明の並べ替えだけに使う
        Vector4 depthPlane{};
    };

    /// @brief カリングの対象にする登録の範囲。Static と Dynamic の一方の [first, last)
    struct CullRange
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

        /// @brief 今フレームの Dynamic の配列を借用する。値は写さず、可視の行だけを描くときに読む
        /// @param missingMaterial 未指定の Slot の代替
        /// @note 次の BeginDynamicFrame か ClearDynamic まで有効であること
        void BeginDynamicFrame(const RenderObjects& objects, const DX12Resources& resources,
            const DXMaterial* missingMaterial);
        /// @brief Dynamic の借用をやめる
        void ClearDynamic();

        /// @brief 指定レイアウトの 1 インスタンス分を指定領域へパックする
        static void PackInstance(std::byte* out, const InstanceLayout& layout, const Matrix4x4_SIMD& worldMatrix,
            std::span<const InstancePropertyOverride> overrides);

        /// @brief Material の Shader が差し替わった Static の SubMesh だけ、インスタンスデータを詰め直す
        /// @note Frame Setup で、差し替えがあったフレームだけ呼ぶ。CullFrustum は詰め直さない
        void RefreshStaticInstances();

        /// @brief 指定視錐台と Pass に対応する密な描画列で出力を置き換える。Static、Dynamic の順に並べる
        /// @return 判定した候補と可視の件数
        /// @note RenderWorld は書き換えない。作業配列も含めて out だけに書くため、別の out なら同時に呼べる
        CullingCounters CullFrustum(const CullView& view, VisibleSet& out) const;

        /// @brief range の登録だけを対象に、密な描画列で出力を置き換える
        /// @return range の中で判定した候補と可視の件数
        CullingCounters CullFrustum(const CullView& view, const CullRange& range, VisibleSet& out) const;

        /// @brief 今フレームの Dynamic の行列を、次のフレームのために写す
        /// @pre 全ビューの記録が終わっている
        void StorePreviousMatrices();

        std::size_t StaticCount() const { return m_staticBounds.Size(); }
        std::size_t DynamicCount() const { return m_objects ? m_objects->count : 0; }
        /// @brief 全登録を破棄する
        void Clear();

    private:
        // 上書き値を持つ Static の SubMesh ごとに、パック済みのインスタンスデータを保持する
        struct InstanceCache
        {
            const MaterialShader* shader = nullptr;     // パック時のレイアウトの元。Material の Shader 差し替えを検出する
            std::vector<std::byte> bytes;               // 空はインスタンス用フィールドなし
        };

        // 上書き値のコピーと、それを詰めたインスタンスデータ
        struct StaticOverrides
        {
            std::vector<InstancePropertyOverride> values; // Shader 差し替え時の再パックに使う
            std::vector<InstanceCache> caches;          // SubMesh 順
        };

        // Static の登録 1 件分。境界箱と行列は、カリングと記録で続けて読むので別の配列に分ける
        struct StaticItem
        {
            EntityHandle entity;                        // 世代の照合と、末尾移動時の逆引き更新に使う
            const DXMesh* mesh = nullptr;               // DX12Resources から借用
            std::vector<const DXMaterial*> materials;   // SubMesh 順
            std::unique_ptr<StaticOverrides> overrides; // 上書きがない個体は持たない
        };

        // 上書き値を持つ登録の、パックしたときから Shader が変わった SubMesh だけを詰め直す
        static void RefreshCaches(StaticItem& item, const Matrix4x4_SIMD& worldMatrix);
        // range の可視物を out の末尾へ足し、件数を counters へ加える
        void AppendVisible(const CullView& view, const CullRange& range, VisibleSet& out, CullingCounters& counters) const;

        // Static は 3 つの密配列を同じ添字で対応させ、削除時は末尾で埋めて詰める
        BoundsSoA m_staticBounds;
        std::vector<Matrix4x4_SIMD> m_staticMatrices;
        std::vector<StaticItem> m_staticItems;
        std::vector<uint32_t> m_staticSparse;           // Entity の index から密配列の添字への逆引き。UINT32_MAX は未登録

        // Dynamic は受け渡し枠の配列をそのまま読み、Mesh と Material は Handle の index で引く
        const RenderObjects* m_objects = nullptr;
        const DX12Resources* m_resources = nullptr;
        const DXMaterial* m_missingMaterial = nullptr;

        // 前フレームの行列。renderId を添字にする。Static は動かないので持たない
        std::vector<Matrix4x4_SIMD> m_previousMatrices;
        std::vector<std::uint8_t> m_previousValid;      // 0 は前フレームで空の行。今の行列を代わりに使う
    };
}

#endif // _RENDER_WORLD_H_
