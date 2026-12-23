/*=============================================================================

 File   : MeshRendererProcess.h
 Desc   : Dynamic な Mesh の描画提出と、Game へ公開する MeshRenderer の操作を定義する。

------------------------------------------------------------------------------

 Date   : 2026/12/20
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _MESH_RENDERER_PROCESS_H_
#define _MESH_RENDERER_PROCESS_H_

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "ECS/Component.h"
#include "ECS/ECSProcessExecution.h"
#include "ECSComponents/Rendering/MeshRenderer.h"
#include "ECSComponents/Rendering/RenderDirty.h"
#include "ECSComponents/Rendering/WorldBounds.h"
#include "Graphics/RenderSubmission.h"

namespace Hestia
{
    class Entity;
    struct TransformCache;
#if HESTIA_EDITOR
    class InspectorBuilder;
    class InspectorLayout;
#endif

    class MeshRendererProcess
    {
    public:
        // WorldBounds は AddProcess / RemoveProcess で MeshRenderer と一緒に着脱する
        using Components = ComponentList<MeshRenderer, WorldBounds, RenderDirty>;

        static constexpr std::uint32_t PARALLEL_GRAIN = 16;    // 1ジョブあたりのChunk数

        /// @brief 今フレームの書き込み先を借り、番号の取得が収まる行数まで先に伸ばす
        static void BeginJobs(std::uint32_t jobCount);

        /// @brief 計算済みの World 行列を使い、Dynamic の Mesh のうち変わったものだけを自分の renderId の行へ書く
        /// @param count Chunk内の行数
        /// @param entities Entity列
        /// @param caches TransformCache列
        /// @param renderers MeshRenderer列
        /// @param bounds 計算済みのワールドAABB列
        /// @param dirties 行の番号の列。まだ持っていなければここで取る
        /// @note PreRenderでTransformProcessとWorldBoundsProcessの後に実行する
        static void Run(std::size_t count, const Entity* entities,
            Read<TransformCache> caches, Read<MeshRenderer> renderers, Read<WorldBounds> bounds,
            Write<RenderDirty> dirties, Without<StaticTag>);

        // 以下は Game の MeshRenderer テーブル（CreateMeshRendererAPI）へ渡す Entity 単位の操作
        // 対象は生存中で破棄予約されていない MeshRenderer。対象不在の Setter は false、Asset の Getter は無効 Handle
        static bool IsValid(EntityHandle entity) noexcept;
        static bool IsActive(EntityHandle entity) noexcept;
        static bool SetActive(EntityHandle entity, bool active) noexcept;
        static AssetHandle<Mesh> GetMesh(EntityHandle entity) noexcept;
        /// @brief 空の Handle は解除。解決できない有効形式の Handle では現在の Mesh を保つ
        static bool SetMesh(EntityHandle entity, AssetHandle<Mesh> mesh);
        static std::size_t GetMaterialCount(EntityHandle entity) noexcept;
        static AssetHandle<Material> GetMaterial(EntityHandle entity, std::size_t index) noexcept;
        /// @brief 範囲外の添字への設定は Slot を伸ばし、間を未設定にする。範囲外の解除は false
        static bool SetMaterial(EntityHandle entity, std::size_t index, AssetHandle<Material> material);
        /// @brief 個体別の上書き値を設定・解除する
        static bool SetInstanceProperty(EntityHandle entity, MaterialPropertyID id, const MaterialPropertyValue& value);
        static bool RemoveInstanceProperty(EntityHandle entity, MaterialPropertyID id);
        static bool ClearInstanceProperties(EntityHandle entity);

#if HESTIA_EDITOR
        /// @brief Mesh と Material スロットを編集する Inspector を定義する
        static InspectorLayout BuildInspector(InspectorBuilder builder);

    private:
        // 保存済みの Material 参照に、Mesh が参照する未割り当ての Slot を補った列を返す
        static std::vector<AssetGuid> GetInspectorMaterials(EntityHandle entity);
#endif

    private:
        // BeginJobsで借りた今フレームの書き込み先。持ち主はGraphicsSystemの枠で、Runの間だけ使う
        static RenderObjects* s_objects;
    };
}

#endif // _MESH_RENDERER_PROCESS_H_