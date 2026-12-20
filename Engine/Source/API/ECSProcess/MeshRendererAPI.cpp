/*=============================================================================

 File   : MeshRendererAPI.cpp
 Desc   : EntityHandle から MeshRenderer を解決し、描画設定を読み書きする。

------------------------------------------------------------------------------

 Date   : 2026/11/16
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "API/ECSProcess/MeshRendererAPI.h"

#include "ECSProcess/Rendering/MeshRendererProcess.h"

namespace Hestia
{
    MeshRendererAPI CreateMeshRendererAPI() noexcept
    {
        // 操作の本体は MeshRendererProcess に置き、ここでは Game へ渡すテーブルへ対応付けるだけにする
        return {
            .IsValid = &MeshRendererProcess::IsValid,
            .IsActive = &MeshRendererProcess::IsActive,
            .SetActive = &MeshRendererProcess::SetActive,
            .GetMesh = &MeshRendererProcess::GetMesh,
            .SetMesh = &MeshRendererProcess::SetMesh,
            .GetMaterialCount = &MeshRendererProcess::GetMaterialCount,
            .GetMaterial = &MeshRendererProcess::GetMaterial,
            .SetMaterial = &MeshRendererProcess::SetMaterial,
            .SetInstanceProperty = &MeshRendererProcess::SetInstanceProperty,
            .RemoveInstanceProperty = &MeshRendererProcess::RemoveInstanceProperty,
            .ClearInstanceProperties = &MeshRendererProcess::ClearInstanceProperties,
        };
    }
}