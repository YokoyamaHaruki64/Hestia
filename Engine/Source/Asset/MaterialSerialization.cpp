/*=============================================================================

 File   : MaterialSerialization.cpp
 Desc   : MaterialのPropertyと永続参照をYAMLへ保存・復元する

------------------------------------------------------------------------------

 Date   : 2026/11/26
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Asset/AssetTraits.h"
#include "Asset/AssetMetadata.h"
#include "Asset/AssetSystem.h"
#include "Asset/PropertyValues.h"
#include "Utility/Include/StringUtils.h"
#include "Log/Logger.h"
#include "Engine/Include/API/SerializeFields.h"
#include "Serialize/Serializer.h"
#include "Serialize/YamlFile.h"

namespace Hestia
{
    namespace
    {
        constexpr uint32_t MATERIAL_VERSION = 2;    // 読み込みはこの版だけを受け付ける
    }

    std::optional<ryml::Tree> Serializer<Material>::Serialize(const Material& material)
    {
        // 読み込み時に Shader を解決できるよう、ファイル由来の Shader だけを受け付ける
        const auto* shader = material.GetShader();
        const auto shaderRef = shader ? AssetSystem::GetReference(shader->GetHandle()) : AssetGuid{};
        if (!shaderRef)
        {
            Logger::Error("Material requires a persistent MaterialShader reference");
            return std::nullopt;
        }

        // 既定値と異なるPropertyをShaderの宣言順で保存する。1つでも保存できなければファイルを作らない
        PropertyValues values;
        const auto current = material.GetPropertyValues();
        for (std::size_t index = 0; const auto& property : shader->GetProperties())
            values.Set(property, current[index++]);
        const auto fields = values.Save("Material");
        return fields.size() == values.GetItems().size() ? Serialize(shaderRef, fields) : std::nullopt;
    }

    std::optional<ryml::Tree> Serializer<Material>::Serialize(const AssetGuid& shader,
        std::span<const SerializedField> overrides)
    {
        if (!shader)
            return std::nullopt;

        // Importと保存で同じMaterialファイル形式を使う
        ryml::Tree tree;
        auto root = tree.rootref();
        root |= ryml::MAP;
        root["version"].save(MATERIAL_VERSION);
        WriteYamlValue(root["shader"], SerializedValue{ shader });
        auto properties = root["properties"];
        properties |= ryml::MAP;
        for (const auto& [name, value] : overrides)
        {
            auto node = properties.append_child();
            node.save_key(ryml::to_csubstr(name), ryml::KEY_DQUO);
            WriteYamlValue(node, value);
        }
        // 差分がない場合も properties キーを残し、{} として 1 行で書く
        if (overrides.empty())
            properties |= ryml::FLOW_SL;
        return tree;
    }

    std::unique_ptr<Material> AssetTraits<Material>::Load(const AssetSource& source)
    {
        // ファイルパス付きでログを残し、nullptr を返す
        const auto& path = source.path;
        const auto fail = [&](std::string_view reason)
        {
            Logger::Error("Material [" + path + "]: " + std::string(reason));
            return std::unique_ptr<Material>{};
        };

        // ファイル形式とShader参照を確認してからPropertyの型を決める
        std::string error;
        const auto tree = YamlReader::Read(PathFromUtf8(path), error);
        if (!tree)
            return fail(error);
        const auto root = tree->crootref();
        if (!root.is_map())
            return fail("expected a YAML map");

        // 版と、version・shader・任意の properties 以外のキーがないことを確認する
        const auto properties = root.find_child("properties");
        const auto versionValue = ReadYamlValue(root.find_child("version"));
        if (!versionValue || SerializeDetail::FromSerializedValue<uint32_t>(*versionValue) != MATERIAL_VERSION)
            return fail("unsupported Material version");
        if (root.num_children() != (properties.readable() ? 3u : 2u) ||
            (properties.readable() && !properties.is_map()))
            return fail("expected version, shader and optional properties");

        // Property の型と既定値を得るため、先に MaterialShader をロードする
        const auto shaderValue = ReadYamlValue(root.find_child("shader"));
        const auto* shaderRef = shaderValue ? std::get_if<AssetGuid>(&shaderValue->value) : nullptr;
        if (!shaderRef || !*shaderRef)
            return fail("invalid MaterialShader reference");
        auto* shader = AssetSystem::Get(AssetSystem::Load<MaterialShader>(*shaderRef));
        if (!shader)
            return fail("could not load MaterialShader " + AssetMetadata::FormatGuid(*shaderRef));

        // 既定値を持つ一時Materialに差分を適用し、全項目が揃ってから登録する
        auto material = std::make_unique<Material>();
        material->SetShader(shader);
        if (properties.readable())
        {
            const auto stored = ReadYamlValue(properties);
            const auto* fields = stored ? std::get_if<SerializedValue::Map>(&stored->value) : nullptr;
            if (!fields)
                return fail("invalid properties");
            PropertyValues values;
            if (!values.Load(*fields, shader->GetPropertyLayout(), "Material [" + path + "]"))
                return nullptr;
            for (const auto& item : values.GetItems())
                material->SetProperty(Material::MakePropertyID(item.name), item.value);
        }
        return material;
    }

    void AssetTraits<Material>::OnRegistered(AssetHandle<Material>, Material& material)
    {
        // 登録した Material の定数を、既存の dirty 同期でレンダー側へ送る
        material.MarkDirty();
    }
}
