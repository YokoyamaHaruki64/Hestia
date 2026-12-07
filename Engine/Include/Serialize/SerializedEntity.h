/*=============================================================================

 File   : SerializedEntity.h
 Desc   : Entityから取得したComponentの名前と値を所有する。

------------------------------------------------------------------------------

 Date   : 2026/11/19
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _SERIALIZED_ENTITY_H_
#define _SERIALIZED_ENTITY_H_

#include <cstdint>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

#include "Engine/Include/API/EntityHandle.h"
#include "Engine/Include/API/AssetTypes.h"
#include "Engine/Include/Scene/SceneSettings.h"

namespace Hestia
{
    struct SerializedValue
    {
        using Array = std::vector<SerializedValue>;

        std::variant<bool, int64_t, uint64_t, double, std::string, Array, AssetGuid> m_value;
        bool operator==(const SerializedValue&) const = default;
    };

    struct SerializedComponent
    {
        std::string m_typeName;
        std::unordered_map<std::string, SerializedValue> m_fields;
    };

    /// @brief Script 型の永続 GUID と .scene に保存する値の差分。
    struct SerializedScript
    {
        AssetGuid m_guid;
        std::unordered_map<std::string, SerializedValue> m_fields;
    };

    using SerializedScriptsByEntity = std::unordered_map<EntityHandle, std::vector<SerializedScript>, EntityHandleHash>;

    /// @brief EntityのComponent構成と保存フィールド。階層を保持する場合は子を所有する
    struct SerializedEntity
    {
        EntityHandle m_source;
        std::vector<SerializedComponent> m_components;
        std::vector<SerializedEntity> m_children;
        bool m_active = true;
        std::vector<SerializedScript> m_scripts;
    };

    /// @brief Scene設定とEntity階層をまとめた保存データ。
    struct SceneSnapshot
    {
        SceneSettings m_settings;
        std::vector<SerializedEntity> m_roots;
    };

    /// @brief 階層の構築結果。全 Entity は保存データを親から子へ辿った順に並ぶ
    struct InstantiatedEntityHierarchies
    {
        std::vector<EntityHandle> m_roots;
        std::vector<EntityHandle> m_entities;
    };
}

#endif // _SERIALIZED_ENTITY_H_
