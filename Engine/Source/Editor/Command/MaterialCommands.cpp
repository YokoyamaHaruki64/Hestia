/*=============================================================================

 File   : MaterialCommands.cpp
 Desc   : Material の Property と Shader の編集を扱う

------------------------------------------------------------------------------

 Date   : 2026/12/06
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Editor/Command/MaterialCommands.h"

#include "Asset/AssetDB.h"
#include "Asset/AssetSystem.h"
#include "Asset/Material.h"
#include "Asset/MaterialShader.h"

namespace Hestia
{
    namespace
    {
        // 編集できる Material を探す。組み込みと、登録から外れたものは除く
        Material* FindEditableMaterial(AssetGuid guid)
        {
            const auto* database = AssetSystem::GetActiveDatabase();
            const auto* info = database ? database->FindByGuid(guid) : nullptr;
            return info && !info->builtin && info->type == AssetType::Material
                ? AssetSystem::Get(AssetSystem::Load<Material>(guid)) : nullptr;
        }

        // 今の Shader と値を写す
        MaterialState GetState(const Material& material)
        {
            const auto* shader = material.GetShader();
            return { shader ? AssetSystem::GetReference(shader->GetHandle()) : AssetGuid{}, material.GetValues() };
        }
    }

    EditorCommandResult EditMaterialCmd::Execute()
    {
        const auto* material = FindEditableMaterial(m_material);
        if (!material)
            return EditorCommandResult::Expired;

        m_before = GetState(*material);
        return HasChange() ? Apply(m_before, m_after) : EditorCommandResult::NoChange;
    }

    EditorCommandResult EditMaterialCmd::Continue(const EditMaterialCmd& next)
    {
        const auto result = Apply(m_after, next.m_after);
        if (result == EditorCommandResult::Applied)
            m_after = next.m_after;
        return result;
    }

    EditorCommandResult EditMaterialCmd::Apply(const MaterialState& from, const MaterialState& to)
    {
        auto* material = FindEditableMaterial(m_material);
        if (!material || GetState(*material) != from)
            return EditorCommandResult::Expired;

        // 読み込めない Shader なら、Material には触らない
        auto* shader = AssetSystem::Get(AssetSystem::Load<MaterialShader>(to.shader));
        if (!shader)
            return EditorCommandResult::Rejected;
        material->SetShader(shader);
        material->SetValues(to.values);
        return EditorCommandResult::Applied;
    }
}
