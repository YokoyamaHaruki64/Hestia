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
        // 共有ヘッダーから Engine 内の AssetSystem を呼ぶための入口を設定する
        AssetAPI api;
        api.mesh = { &AssetSystem::Load<Mesh>, &AssetSystem::Get<Mesh>,
            &AssetSystem::Register<Mesh>, &AssetSystem::Load<Mesh>, &AssetSystem::GetReference<Mesh> };
        api.texture = { &AssetSystem::Load<Texture>, &AssetSystem::Get<Texture>,
            &AssetSystem::Register<Texture>, &AssetSystem::Load<Texture>, &AssetSystem::GetReference<Texture> };
        api.prefab = { &AssetSystem::Load<Prefab>, &AssetSystem::Get<Prefab>,
            nullptr, &AssetSystem::Load<Prefab>, &AssetSystem::GetReference<Prefab> };
        api.material = { &AssetSystem::Load<Material>, &AssetSystem::Get<Material>,
            nullptr, &AssetSystem::Load<Material>, &AssetSystem::GetReference<Material> };
        api.shader = { &AssetSystem::Load<MaterialShader>, &AssetSystem::Get<MaterialShader>,
            nullptr, &AssetSystem::Load<MaterialShader>, &AssetSystem::GetReference<MaterialShader> };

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
