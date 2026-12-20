/*=============================================================================

 File   : MeshRenderer.h
 Desc   : Mesh描画用のComponentと描画収集Processを定義する

------------------------------------------------------------------------------

 Date   : 2026/11/09
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _MESH_RENDERER_H_
#define _MESH_RENDERER_H_

#include "ECS/Component.h"
#include "ECS/ECSProcessExecution.h"
#include <cstddef>
#include <vector>
#include "Graphics/InstancePropertyBlock.h"
#include "Engine/Include/API/SerializeFields.h"

namespace Hestia
{
    class Entity;
    class Material;
    struct Mesh;
    struct TransformCache;
#if HESTIA_EDITOR
    class InspectorBuilder;
    class InspectorLayout;
#endif

    /// @brief Renderer種別で共有する設定の格納先
    struct RendererSettings
    {
    };

    /// @brief EntityのMesh描画に必要な設定とAssetへの非所有参照を保持する
    /// @note MeshとMaterialはAssetSystemの寿命内で使用する
    struct MeshRenderer
    {
        bool active = true;
        RendererSettings settings;
        const Mesh* mesh = nullptr;
        std::vector<const Material*> materials; // SubMeshのMaterialSlotに対応
        InstancePropertyBlock instanceProperties;

        SERIALIZE_FIELDS(
            ("mesh", &MeshRenderer::GetMeshReference, &MeshRenderer::SetMeshReference)
            ("materials", &MeshRenderer::GetMaterialReferences, &MeshRenderer::SetMaterialReferences)
        )


        /// @brief 現在の Mesh を保存・編集用の GUID で取得する
        static AssetGuid GetMeshReference(EntityHandle entity);
        /// @brief Mesh を GUID から解決する。空参照で解除する
        static bool SetMeshReference(EntityHandle entity, const AssetGuid& ref);
        /// @brief 登録済みの Material 参照を空スロットも含めて順番に取得する
        static std::vector<AssetGuid> GetMaterialReferences(EntityHandle entity);
        /// @brief 同じ添字のスロットに Material 参照を設定する
        static bool SetMaterialReferences(EntityHandle entity, const std::vector<AssetGuid>& refs);
    };

    class MeshRendererProcess
    {
    public:
        using Components = ComponentList<MeshRenderer>;

        /// @brief 計算済みの World 行列を使い、Dynamic の Mesh だけを提出する
        /// @param count Chunk内の行数
        /// @param entities Entity列
        /// @param caches TransformCache列
        /// @param renderers MeshRenderer列
        /// @note PreRenderでTransformProcessの後に実行する
        static void Run(std::size_t count, const Entity* entities,
            Read<TransformCache> caches, Read<MeshRenderer> renderers, Without<StaticTag>);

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
    };
}

#endif // _MESH_RENDERER_H_
