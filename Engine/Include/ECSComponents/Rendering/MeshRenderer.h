/*=============================================================================

 File   : MeshRenderer.h
 Desc   : Mesh 描画の Component のデータと保存用の参照の操作を定義する。

------------------------------------------------------------------------------

 Date   : 2026/11/09
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _MESH_RENDERER_H_
#define _MESH_RENDERER_H_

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

}

#endif // _MESH_RENDERER_H_
