/*=============================================================================

 File   : MaterialCommands.cpp
 Desc   : Material の Property と Shader の編集を扱う

------------------------------------------------------------------------------

 Date   : 2026/12/06
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Editor/Command/MaterialCommands.h"

#include <utility>

#include "Asset/AssetDB.h"
#include "Asset/AssetSystem.h"
#include "Asset/Material.h"
#include "Asset/MaterialShader.h"

namespace Hestia
{
    namespace
    {
        Material* FindEditableMaterial(AssetGuid guid)
        {
            const auto* database = AssetSystem::GetActiveDatabase();
            const auto* info = database ? database->FindByGuid(guid) : nullptr;
            return info && !info->builtin && info->type == AssetType::Material
                ? AssetSystem::Get(AssetSystem::Load<Material>(guid)) : nullptr;
        }

        AssetGuid GetShaderGuid(const Material& material)
        {
            const auto* shader = material.GetShader();
            return shader ? AssetSystem::GetReference(shader->GetHandle()) : AssetGuid{};
        }
    }

    SetMaterialPropertyCmd::SetMaterialPropertyCmd(AssetGuid material, MaterialPropertyID property,
        MaterialPropertyValue value) : m_material(material), m_property(property), m_after(std::move(value))
    {
    }

    EditorCommandResult SetMaterialPropertyCmd::Execute()
    {
        return Apply(m_after, nullptr);
    }

    EditorCommandResult SetMaterialPropertyCmd::Undo()
    {
        return m_before ? Apply(*m_before, &m_after) : EditorCommandResult::Rejected;
    }

    EditorCommandResult SetMaterialPropertyCmd::Redo()
    {
        return m_before ? Apply(m_after, &*m_before) : EditorCommandResult::Rejected;
    }

    EditorCommandResult SetMaterialPropertyCmd::Apply(const MaterialPropertyValue& value,
        const MaterialPropertyValue* expected)
    {
        // Shader が替わった履歴や、別の処理が更新した値を上書きしない
        auto* material = FindEditableMaterial(m_material);
        if (!material || (expected && GetShaderGuid(*material) != m_shader))
            return EditorCommandResult::Expired;
        const auto* current = material->FindPropertyValue(m_property);
        if (!current || current->index() != value.index())
            return expected ? EditorCommandResult::Expired : EditorCommandResult::Rejected;
        if (expected && !Material::PropertyValuesEqual(*current, *expected))
            return EditorCommandResult::Expired;
        if (Material::PropertyValuesEqual(*current, value))
            return EditorCommandResult::NoChange;

        // 最初の実値を残し、キャッシュ更新は Material の Setter に委ねる
        if (!m_before)
        {
            m_before = *current;
            m_shader = GetShaderGuid(*material);
        }
        return material->SetProperty(m_property, value) ? EditorCommandResult::Applied : EditorCommandResult::Rejected;
    }

    EditorCommandResult SetMaterialPropertyCmd::Continue(const SetMaterialPropertyCmd& next)
    {
        if (m_material != next.m_material || m_property != next.m_property)
            return EditorCommandResult::Expired;
        const auto result = Apply(next.m_after, &m_after);
        if (result == EditorCommandResult::Applied)
            m_after = next.m_after;
        return result;
    }

    bool SetMaterialPropertyCmd::HasChange() const
    {
        return m_before && !Material::PropertyValuesEqual(*m_before, m_after);
    }

    SetMaterialShaderCmd::SetMaterialShaderCmd(AssetGuid material, AssetGuid shader)
        : m_material(material), m_after(shader)
    {
    }

    EditorCommandResult SetMaterialShaderCmd::Execute()
    {
        // 新しい Shader にない Property も、旧 Shader の宣言順で保存する
        auto* material = FindEditableMaterial(m_material);
        if (!material)
            return EditorCommandResult::Expired;
        m_before = GetShaderGuid(*material);
        if (m_before == m_after)
            return EditorCommandResult::NoChange;
        if (!m_before)
            return EditorCommandResult::Rejected;
        m_previousValues.assign(material->GetPropertyValues().begin(), material->GetPropertyValues().end());
        return Apply(m_after, m_before, false);
    }

    EditorCommandResult SetMaterialShaderCmd::Undo()
    {
        return Apply(m_before, m_after, true);
    }

    EditorCommandResult SetMaterialShaderCmd::Redo()
    {
        return Apply(m_after, m_before, false);
    }

    EditorCommandResult SetMaterialShaderCmd::Apply(AssetGuid target, AssetGuid expected, bool restore)
    {
        auto* material = FindEditableMaterial(m_material);
        if (!material || GetShaderGuid(*material) != expected)
            return EditorCommandResult::Expired;
        const auto* info = AssetSystem::GetActiveDatabase()->FindByGuid(target);
        if (!info || info->type != AssetType::MaterialShader)
            return EditorCommandResult::Expired;
        auto* shader = AssetSystem::Get(AssetSystem::Load<MaterialShader>(target));
        if (!shader)
            return EditorCommandResult::Rejected;

        // 復元に必要な型が揃っていることを差し替え前に確認する
        const auto properties = shader->GetProperties();
        if (restore)
        {
            if (properties.size() != m_previousValues.size())
                return EditorCommandResult::Expired;
            for (std::size_t index = 0; index < properties.size(); ++index)
            {
                if (properties[index].defaultValue.index() != m_previousValues[index].index())
                    return EditorCommandResult::Expired;
            }
        }
        material->SetShader(shader);
        if (restore)
        {
            for (std::size_t index = 0; index < properties.size(); ++index)
                material->SetProperty(Material::MakePropertyID(properties[index].name), m_previousValues[index]);
        }
        return EditorCommandResult::Applied;
    }
}
