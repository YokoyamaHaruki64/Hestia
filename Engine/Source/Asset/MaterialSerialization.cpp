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
#include "Utility/Include/StringUtils.h"
#include "Log/Logger.h"
#include "Engine/Include/API/SerializeFields.h"
#include "Serialize/Serializer.h"
#include "Serialize/YamlFile.h"

#include <array>
#include <cmath>
#include <unordered_set>

namespace Hestia
{
    namespace
    {
        constexpr uint32_t MATERIAL_VERSION = 2;    // 読み込みはこの版だけを受け付ける

        // 有限な float 列を YAML 配列へ変換する。NaN と無限大は失敗
        std::optional<SerializedValue> EncodeFloats(std::span<const float> values)
        {
            SerializedValue::Array result;
            result.reserve(values.size());
            for (const float value : values)
            {
                if (!std::isfinite(value))
                    return std::nullopt;
                result.push_back(SerializeDetail::ToSerializedValue(value));
            }
            return SerializedValue{ std::move(result) };
        }

        // Property 値を保存形式へ変換する。Texture は永続参照、ベクトルと行列は配列にする
        std::optional<SerializedValue> EncodeProperty(const MaterialPropertyValue& value)
        {
            return std::visit([]<class T>(const T& item) -> std::optional<SerializedValue>
            {
                if constexpr (std::is_same_v<T, AssetHandle<Texture>>)
                {
                    // 永続参照を持たない有効な Texture は復元できないため保存しない
                    const auto ref = AssetSystem::GetReference(item);
                    if (item.IsValid() && !ref)
                        return std::nullopt;
                    return SerializedValue{ ref };
                }
                else if constexpr (std::is_same_v<T, Vector2>)
                    return EncodeFloats(std::array{ item.x, item.y });
                else if constexpr (std::is_same_v<T, Vector3>)
                    return EncodeFloats(std::array{ item.x, item.y, item.z });
                else if constexpr (std::is_same_v<T, Vector4>)
                    return EncodeFloats(std::array{ item.x, item.y, item.z, item.w });
                else if constexpr (std::is_same_v<T, Color>)
                    return EncodeFloats(std::array{ item.r, item.g, item.b, item.a });
                else if constexpr (std::is_same_v<T, Matrix3x3> || std::is_same_v<T, Matrix4x4>)
                {
                    SerializedValue::Array rows;
                    rows.reserve(std::size(item.m));
                    for (const auto& row : item.m)
                    {
                        auto encoded = EncodeFloats(row);
                        if (!encoded)
                            return std::nullopt;
                        rows.push_back(std::move(*encoded));
                    }
                    return SerializedValue{ std::move(rows) };
                }
                else
                {
                    if constexpr (std::is_same_v<T, float>)
                    {
                        if (!std::isfinite(item))
                            return std::nullopt;
                    }
                    return SerializeDetail::ToSerializedValue(item);
                }
            }, value);
        }

        // 要素数が output と一致する有限な float 配列だけを読み込む
        bool DecodeFloats(const SerializedValue& value, std::span<float> output)
        {
            const auto* entries = std::get_if<SerializedValue::Array>(&value.value);
            if (!entries || entries->size() != output.size())
                return false;
            for (size_t i = 0; i < output.size(); ++i)
            {
                const auto decoded = SerializeDetail::FromSerializedValue<float>((*entries)[i]);
                if (!decoded || !std::isfinite(*decoded))
                    return false;
                output[i] = *decoded;
            }
            return true;
        }

        // 保存値を Shader 定義の型で解釈して Property 値へ戻す
        std::optional<MaterialPropertyValue> DecodeProperty(const SerializedValue& value,
            const MaterialPropertyDesc& property)
        {
            // Shaderの定義から期待する型を得て、配列の各成分と参照も検証する
            return std::visit([&]<class T>(const T&) -> std::optional<MaterialPropertyValue>
            {
                if constexpr (std::is_same_v<T, AssetHandle<Texture>>)
                {
                    const auto* ref = std::get_if<AssetGuid>(&value.value);
                    if (!ref)
                        return std::nullopt;
                    // 空の参照は既定 Texture を表す
                    if (!*ref)
                        return T{};

                    const auto handle = AssetSystem::Load<Texture>(*ref);
                    if (handle.IsValid())
                        return handle;
                }
                else if constexpr (std::is_same_v<T, Matrix3x3> || std::is_same_v<T, Matrix4x4>)
                {
                    T decoded{};
                    const auto* rows = std::get_if<SerializedValue::Array>(&value.value);
                    if (!rows || rows->size() != std::size(decoded.m))
                        return std::nullopt;
                    for (size_t i = 0; i < rows->size(); ++i)
                    {
                        if (!DecodeFloats((*rows)[i], decoded.m[i]))
                            return std::nullopt;
                    }
                    return decoded;
                }
                else if constexpr (std::is_same_v<T, Vector2> || std::is_same_v<T, Vector3> ||
                    std::is_same_v<T, Vector4> || std::is_same_v<T, Color>)
                {
                    constexpr size_t count = std::is_same_v<T, Vector2> ? 2 : std::is_same_v<T, Vector3> ? 3 : 4;
                    float components[count];
                    if (!DecodeFloats(value, components))
                        return std::nullopt;
                    if constexpr (count == 2)
                        return T{ components[0], components[1] };
                    else if constexpr (count == 3)
                        return T{ components[0], components[1], components[2] };
                    else
                        return T{ components[0], components[1], components[2], components[3] };
                }
                else
                {
                    const auto decoded = SerializeDetail::FromSerializedValue<T>(value);
                    if (decoded && (!std::is_same_v<T, float> || std::isfinite(*decoded)))
                        return *decoded;
                }
                return std::nullopt;
            }, property.defaultValue);
        }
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

        // 既定値と異なるPropertyをShaderの宣言順で保存する
        std::vector<std::pair<std::string_view, SerializedValue>> overrides;
        for (const auto& property : shader->GetProperties())
        {
            const auto* current = material.FindPropertyValue(Material::MakePropertyID(property.name));
            const auto encoded = current ? EncodeProperty(*current) : std::nullopt;
            if (!encoded)
            {
                Logger::Error("Could not serialize Material Property '" + property.name + "'");
                return std::nullopt;
            }
            const auto defaultValue = EncodeProperty(property.defaultValue);
            if (defaultValue && *defaultValue == *encoded)
                continue;

            overrides.emplace_back(property.name, *encoded);
        }
        return Serialize(shaderRef, overrides);
    }

    std::optional<ryml::Tree> Serializer<Material>::Serialize(const AssetGuid& shader,
        std::span<const std::pair<std::string_view, SerializedValue>> overrides)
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
            std::unordered_set<std::string_view> names;
            for (const auto node : properties.children())
            {
                const auto key = node.key();
                const std::string_view name(key.str, key.len);
                // Property は名前のハッシュで引くため、衝突した別名を受け付けないよう名前の一致まで確かめる
                const auto* property = shader->FindProperty(name);
                if (!property || property->name != name || !names.insert(name).second)
                    return fail("unknown or duplicate Property '" + std::string(name) + "'");

                const auto value = ReadYamlValue(node);
                const auto decoded = value ? DecodeProperty(*value, *property) : std::nullopt;
                if (!decoded || !material->SetProperty(Material::MakePropertyID(name), *decoded))
                    return fail("invalid value or reference for Property '" + std::string(name) + "'");
            }
        }
        return material;
    }

    void AssetTraits<Material>::OnRegistered(AssetHandle<Material>, Material& material)
    {
        // 登録した Material の定数を、既存の dirty 同期でレンダー側へ送る
        material.MarkDirty();
    }
}
