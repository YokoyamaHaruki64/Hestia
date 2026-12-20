/*=============================================================================

 File   : EntitySerializer.cpp
 Desc   : EntityのスナップショットからRapidYAMLのTreeを作成する。

------------------------------------------------------------------------------

 Date   : 2026/11/19
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Serialize/Serializer.h"

#include <string>
#include <algorithm>

#include "ECS/ComponentRegistry.h"
#include "Asset/AssetMetadata.h"
#include "ECS/ECSSystem.h"
#include "Log/Logger.h"
#include "Serialize/SerializedEntity.h"
#include "Serialize/YamlFile.h"

namespace Hestia
{
    namespace
    {
        // Prefab 名を書き込み、Entity を追加する entities 配列を返す。名前が空なら無効なノード
        ryml::NodeRef BeginPrefab(ryml::Tree& tree, std::string_view prefabName)
        {
            if (prefabName.empty())
            {
                Logger::Error("Entity YAML requires a Prefab name");
                return {};
            }

            auto root = tree.rootref();
            root |= ryml::MAP;
            root["prefabName"].save(ryml::csubstr(prefabName.data(), prefabName.size()), ryml::VAL_DQUO);
            auto entities = root["entities"];
            entities |= ryml::SEQ;
            return entities;
        }

        // Registry に登録済みの Component と保存フィールドだけを書き込む
        bool WriteComponents(ryml::NodeRef components, const SerializedEntity& entity,
            const ComponentRegistry& registry)
        {
            // フィールドはMapの反復順に依存せず、Registryの宣言順で出力する
            components |= ryml::MAP;
            for (const auto& component : entity.components)
            {
                const auto* info = registry.FindInfo(component.typeName);
                if (info == nullptr)
                {
                    Logger::Error("Entity YAML contains an unregistered Component: " + component.typeName);
                    return false;
                }

                const ryml::csubstr typeName(component.typeName.data(), component.typeName.size());
                if (components.has_child(typeName))
                {
                    Logger::Error("Entity YAML contains a duplicate Component: " + component.typeName);
                    return false;
                }
                auto fields = components.append_child();
                fields.save_key(typeName, ryml::KEY_DQUO);
                fields |= ryml::MAP;

                size_t writtenFields = 0;
                for (const auto& field : info->serializeFields)
                {
                    const auto found = component.fields.find(std::string(field.name));
                    if (found == component.fields.end())
                        continue;

                    auto fieldNode = fields.append_child();
                    fieldNode.save_key(ryml::csubstr(field.name.data(), field.name.size()), ryml::KEY_DQUO);
                    WriteYamlValue(fieldNode, found->second);
                    ++writtenFields;
                }

                // Registry にないフィールドが残る場合は黙って捨てず失敗とする
                if (writtenFields != component.fields.size())
                {
                    Logger::Error("Entity YAML fields do not match the Registry: " + component.typeName);
                    return false;
                }
            }
            return true;
        }

        // Entity 1 件を ID・親 ID・Component として追記する。Scene では active と Script も書く
        bool WriteEntity(ryml::NodeRef entities, const SerializedEntity& entity,
            const ComponentRegistry& registry, uint64_t id, uint64_t parentId, bool scene)
        {
            // 親子関係にはファイル内のIDを使う
            auto entry = entities.append_child();
            entry |= ryml::MAP;
            entry["id"].save(id);
            if (parentId != 0)
                entry["parent"].save(parentId);

            // Prefab は active と Script を保存しない
            if (scene)
            {
                entry["active"].set_val(entity.active ? "true" : "false");
                if (!entity.scripts.empty())
                {
                    auto scripts = entry["scripts"];
                    scripts |= ryml::SEQ;
                    for (const auto& script : entity.scripts)
                    {
                        if (!script.guid)
                        {
                            Logger::Error("Scene YAML contains an invalid Script reference");
                            return false;
                        }
                        auto item = scripts.append_child();
                        item |= ryml::MAP;
                        item["guid"].save(ryml::to_csubstr(AssetMetadata::FormatGuid(script.guid)));
                        if (!script.fields.empty())
                        {
                            // 保存順を名前で固定し、同じ値で保存し直したときの差分を抑える
                            using Field = decltype(script.fields)::value_type;
                            std::vector<const Field*> orderedFields;
                            orderedFields.reserve(script.fields.size());
                            for (const auto& field : script.fields)
                                orderedFields.push_back(&field);
                            std::ranges::sort(orderedFields, {}, &Field::first);

                            auto fields = item["fields"];
                            fields |= ryml::MAP;
                            for (const auto* field : orderedFields)
                            {
                                const auto& [name, value] = *field;
                                auto node = fields.append_child();
                                node.save_key(ryml::csubstr(name.data(), name.size()), ryml::KEY_DQUO);
                                WriteYamlValue(node, value);
                            }
                        }
                    }
                }
            }
            return WriteComponents(entry["components"], entity, registry);
        }

        // 全ルートの階層を親が子より先に並ぶ順で entities へ書き込む
        bool WriteHierarchy(ryml::NodeRef entities, std::span<const SerializedEntity> roots, bool scene)
        {
            const auto* registry = ECSSystem::GetRegistry();
            if (!registry)
            {
                Logger::Error("Entity YAML requires an initialized ComponentRegistry");
                return false;
            }

            // ルートをまたいで使うファイル内IDを、深さ優先で割り当てる
            uint64_t nextId = 1;
            const auto append = [&](this const auto& self, const SerializedEntity& entity, uint64_t parentId) -> bool
            {
                const uint64_t id = nextId++;
                if (!WriteEntity(entities, entity, *registry, id, parentId, scene))
                    return false;

                for (const auto& child : entity.children)
                {
                    if (!self(child, id))
                        return false;
                }
                return true;
            };

            for (const auto& root : roots)
            {
                if (!append(root, 0))
                    return false;
            }
            return true;
        }

    }

    std::optional<ryml::Tree> Serializer<Prefab>::Serialize(const SerializedEntity& root, std::string_view prefabName)
    {
        ryml::Tree tree;
        auto entities = BeginPrefab(tree, prefabName);
        if (!entities.readable() || !WriteHierarchy(entities, { &root, 1 }, false))
            return std::nullopt;
        return tree;
    }

    std::optional<ryml::Tree> Serializer<std::span<const SerializedEntity>>::Serialize(
        std::span<const SerializedEntity> roots, const SceneSettings& sceneSettings)
    {
        // 設定がある場合だけキーを追加し、Prefabと同じEntity形式で階層を出力する
        ryml::Tree tree;
        auto document = tree.rootref();
        document |= ryml::MAP;
        document["version"].save(2);
        if (sceneSettings.skyMaterial || sceneSettings.skyTexture)
        {
            // 指定のあるAsset参照だけを書き出し、省略時の復元はSceneSystemに任せる
            auto settings = document["settings"];
            settings |= ryml::MAP;
            const auto writeReference = [&settings](ryml::csubstr key, const AssetGuid& guid)
            {
                if (!guid)
                    return;
                auto reference = settings[key];
                reference |= ryml::MAP;
                reference["guid"].save(ryml::to_csubstr(AssetMetadata::FormatGuid(guid)));
            };
            writeReference("skyMaterial", sceneSettings.skyMaterial);
            writeReference("skyTexture", sceneSettings.skyTexture);
        }
        auto entities = document["entities"];
        entities |= ryml::SEQ;
        if (roots.empty())
            entities |= ryml::FLOW_SL;
        if (!WriteHierarchy(entities, roots, true))
            return std::nullopt;
        return tree;
    }
}
