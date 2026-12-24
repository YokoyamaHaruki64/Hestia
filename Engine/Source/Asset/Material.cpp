/*=============================================================================

 File   : Material.cpp
 Desc   : Material の Property 値、GPU 転送用キャッシュ、Shader 参照を実装する。

------------------------------------------------------------------------------

 Date   : 2026/11/06
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Asset/Material.h"
#include "Asset/MaterialShader.h"
#include "Graphics/RenderSubmission.h"
#include "Utility/Include/StringUtils.h"

#include <cstring>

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
        // Shader 定義に依存する値を捨て、描画側へ再同期させる
        m_shader = nullptr;
        m_values.clear();
        m_constantBuffer.clear();
        ++m_valueRevision;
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

        // 新しい定義を既定値で埋め、移行できる値だけを引き継ぐ
        std::vector<MaterialPropertyValue> values;
        std::vector<std::byte> constants;
        if (shader != nullptr)
        {
            values.reserve(shader->GetProperties().size());
            constants.resize(shader->GetConstantBufferSize());
            for (const MaterialPropertyDesc& property : shader->GetProperties())
            {
                // 旧 Shader に同名・同型の Property があれば現在値を引き継ぐ
                const MaterialPropertyValue* value = &property.defaultValue;
                const auto* previous = m_shader != nullptr ? m_shader->FindProperty(property.name) : nullptr;
                if (previous && previous->defaultValue.index() == value->index())
                    value = &m_values[previous - m_shader->GetProperties().data()];

                // Texture の SRV インデックスは GPU 側の同期処理で解決する
                values.push_back(*value);
                WriteConstant(constants, property, *value);
            }

            // 新しい逆索引を登録できてから旧 Shader との参照を解除
            shader->m_materials.push_back(this);
        }

        if (m_shader != nullptr)
            std::erase(m_shader->m_materials, this);

        // 構築済みの値とキャッシュへ差し替え、描画側へ再転送を要求する
        m_shader = shader;
        m_values = std::move(values);
        m_constantBuffer = std::move(constants);
        ++m_valueRevision;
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

        // 値が変わらない場合は世代と dirty を進めない
        MaterialPropertyValue& current = m_values[property - m_shader->GetProperties().data()];
        if (PropertyValuesEqual(current, value))
            return true;

        // 数値は変更箇所だけキャッシュへ反映する
        WriteConstant(m_constantBuffer, *property, value);
        current = value;
        ++m_valueRevision;
        MarkDirty();
        return true;
    }

    bool Material::PropertyValuesEqual(const MaterialPropertyValue& left, const MaterialPropertyValue& right)
    {
        if (left.index() != right.index())
            return false;

        // 詰めた後の色が同じでも、色と段数の組が違えば別の値になるよう、保持している値をそのまま比べる
        return std::visit([&right]<class T>(const T& value)
        {
            static_assert(std::is_trivially_copyable_v<T>);
            return std::memcmp(&value, &std::get<T>(right), sizeof(T)) == 0;
        }, left);
    }

    const MaterialPropertyValue* Material::FindPropertyValue(MaterialPropertyID id) const
    {
        const MaterialPropertyDesc* property = m_shader != nullptr ? m_shader->FindProperty(id) : nullptr;
        if (property == nullptr)
        {
            Logger::Error("Material property is missing");
            return nullptr;
        }

        return &m_values[property - m_shader->GetProperties().data()];
    }
}
