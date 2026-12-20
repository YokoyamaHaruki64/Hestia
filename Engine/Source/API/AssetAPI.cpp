/*=============================================================================

 File   : AssetAPI.cpp
 Desc   : AssetAPI の DLL 境界操作を AssetSystem へ委譲する。

------------------------------------------------------------------------------

 Date   : 2026/10/15
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "API/AssetAPI.h"

#include "Asset/AssetSystem.h"

namespace Hestia
{
    AssetAPI CreateAssetAPI() noexcept
    {
        // 型の一覧から、AssetSystem の static 窓口に結び付けた型ごとの表を作る
        AssetAPI api;
        [&api]<class... Types>(TypeList<Types...>)
        {
            ((api.GetOperations<Types>() = { &AssetSystem::Load<Types>, &AssetSystem::Get<Types>,
                &AssetSystem::Load<Types>, &AssetSystem::GetReference<Types> }), ...);
        }(AssetTypeList{});

        // Facade で解決済みの実体を受け、既存の型検証と Shader 更新処理を使う
        api.materialOperations = {
            [](const Material* material, MaterialPropertyID id, MaterialPropertyValue& out)
            {
                const auto* value = material->FindPropertyValue(id);
                if (!value)
                    return false;
                out = *value;
                return true;
            },
            [](Material* material, MaterialPropertyID id, const MaterialPropertyValue& value)
            {
                return material->SetProperty(id, value);
            },
            [](const Material* material)
            {
                const auto* shader = material->GetShader();
                return shader ? shader->GetHandle() : AssetHandle<MaterialShader>{};
            },
            [](Material* material, MaterialShader* shader) { material->SetShader(shader); }
        };
        return api;
    }
}
