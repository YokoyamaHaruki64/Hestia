/*=============================================================================

 File   : Material.cpp
 Desc   : Material の Property 値と Shader 参照を実装する。

------------------------------------------------------------------------------

 Date   : 2026/11/06
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Asset/Material.h"
#include "Asset/MaterialShader.h"
#include "Utility/Include/StringUtils.h"
#include "Log/Logger.h"

namespace Hestia
{
    std::vector<Material*> Material::s_dirtyMaterials;

    Material::~Material()
    {
        // dirty 一覧と Shader の逆索引に破棄済みの参照を残さない
        if (m_dirty)
            std::erase(s_dirtyMaterials, this);

        if (m_shader != nullptr)
            std::erase(m_shader->m_materials, this);
    }

    void Material::MarkDirty()
    {
        if (m_dirty)
            return;

        m_dirty = true;
        s_dirtyMaterials.push_back(this);
    }

    std::vector<Material*> Material::ConsumeDirtyMaterials()
    {
        std::vector<Material*> dirty = std::move(s_dirtyMaterials);
        s_dirtyMaterials.clear();
        // デストラクタが一覧から外すため、null は含まれない
        for (Material* material : dirty)
            material->m_dirty = false;
        return dirty;
    }

    void Material::OnShaderDestroyed()
    {
        m_shader = nullptr;
        MarkDirty();
    }

    MaterialPropertyID Material::MakePropertyID(std::string_view name)
    {
        return StringToHash(name);
    }

    void Material::SetShader(MaterialShader* shader)
    {
        if (shader == m_shader)
            return;

        // 逆索引を付け替え、描画側へ再転送を要求する
        if (m_shader != nullptr)
            std::erase(m_shader->m_materials, this);
        if (shader != nullptr)
            shader->m_materials.push_back(this);
        m_shader = shader;
        MarkDirty();
    }

    void Material::SetValues(PropertyValues values)
    {
        m_values = std::move(values);
        MarkDirty();
    }

    bool Material::SetProperty(MaterialPropertyID id, const MaterialPropertyValue& value)
    {
        const MaterialPropertyDesc* property = m_shader != nullptr ? m_shader->FindProperty(id) : nullptr;
        if (property == nullptr || property->defaultValue.index() != value.index())
        {
            Logger::Error("Material property is missing or has a different type");
            return false;
        }

        // 値が変わったときだけ描画側へ送り直す
        if (m_values.Set(*property, value))
            MarkDirty();
        return true;
    }

    const MaterialPropertyValue* Material::FindPropertyValue(MaterialPropertyID id) const
    {
        const MaterialPropertyDesc* property = m_shader != nullptr ? m_shader->FindProperty(id) : nullptr;
        if (property == nullptr)
        {
            Logger::Error("Material property is missing");
            return nullptr;
        }

        return &m_values.Get(*property);
    }
}
