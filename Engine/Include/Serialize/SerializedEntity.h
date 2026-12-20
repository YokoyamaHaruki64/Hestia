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

        std::variant<bool, int64_t, uint64_t, double, std::string, Array, AssetGuid> value;    // 空の AssetGuid は null 参照を表す
        bool operator==(const SerializedValue&) const = default;
    };

    struct SerializedComponent
    {
        std::string typeName;
        std::unordered_map<std::string, SerializedValue> fields;
    };

    /// @brief Script 型の永続 GUID と .scene に保存する値の差分。
    struct SerializedScript
    {
        AssetGuid guid;
        std::unordered_map<std::string, SerializedValue> fields;
    };

    using SerializedScriptsByEntity = std::unordered_map<EntityHandle, std::vector<SerializedScript>, EntityHandleHash>;

    /// @brief EntityのComponent構成と保存フィールド。階層を保持する場合は子を所有する
    struct SerializedEntity
    {
        EntityHandle source;
        std::vector<SerializedComponent> components;
        std::vector<SerializedEntity> children;
        bool active = true;
        std::vector<SerializedScript> scripts;
    };

    /// @brief Scene設定とEntity階層をまとめた保存データ。
    struct SceneSnapshot
    {
        SceneSettings settings;
        std::vector<SerializedEntity> roots;
    };

    /// @brief 階層の構築結果。全 Entity は保存データを親から子へ辿った順に並ぶ
    struct InstantiatedEntityHierarchies
    {
        std::vector<EntityHandle> roots;
        std::vector<EntityHandle> entities;
    };
}

#endif // _SERIALIZED_ENTITY_H_
