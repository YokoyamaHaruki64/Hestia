/*=============================================================================

 File   : SerializeController.h
 Desc   : 生成された Script の private フィールド操作を型消去して登録する。

=============================================================================*/

#ifndef _GAME_CORE_SERIALIZE_CONTROLLER_H_
#define _GAME_CORE_SERIALIZE_CONTROLLER_H_

#include <optional>

#include "Engine/Include/API/ScriptFieldValue.h"
#include "Engine/Include/API/SerializeFields.h"
#include "GameCore/Include/Facade/GameAssets.h"

namespace HestiaGame::Detail
{
    /// @brief Script の Facade は解決済みの値から永続 GUID を保存する。
    template<class T>
    Hestia::SerializedValue SerializeScriptField(const T& field)
    {
        if constexpr (GameAssetTypeOf<T>() != Hestia::AssetType::None)
            return { AssetAccess::Guid(field) };
        else
            return Hestia::SerializeDetail::ToSerializedValue(field);
    }

    /// @brief GUID を宣言型で解決し、見つからない参照は復元失敗として返す。
    template<class T>
    std::optional<T> DeserializeScriptField(const Hestia::SerializedValue& value)
    {
        if constexpr (GameAssetTypeOf<T>() != Hestia::AssetType::None)
        {
            const auto* guid = std::get_if<Hestia::AssetGuid>(&value.value);
            if (!guid)
                return std::nullopt;
            if (!*guid)
                return T{};
            T asset = Assets::Load<T>(*guid);
            return asset.IsValid() ? std::optional<T>(asset) : std::nullopt;
        }
        else
            return Hestia::SerializeDetail::FromSerializedValue<T>(value);
    }

    /// @brief 生成された Script のアクセス関数を具象型へ委譲する。
    struct SerializeController
    {
        using Reader = std::optional<Hestia::ScriptFieldValue> (*)(const void*, std::string_view);
        using ReadAllFields = std::vector<Hestia::ScriptFieldValue> (*)(const void*);
        using Writer = bool (*)(void*, std::string_view, const Hestia::SerializedValue&);

        template<class T>
        static std::optional<Hestia::ScriptFieldValue> Read(const void* instance, std::string_view name)
        {
            return static_cast<const T*>(instance)->ReadSerializedField(name);
        }

        template<class T>
        static std::vector<Hestia::ScriptFieldValue> ReadAll(const void* instance)
        {
            return static_cast<const T*>(instance)->ReadAllSerializedFields();
        }

        template<class T>
        static bool Write(void* instance, std::string_view name, const Hestia::SerializedValue& value)
        {
            return static_cast<T*>(instance)->WriteSerializedField(name, value);
        }
    };
}

#endif // _GAME_CORE_SERIALIZE_CONTROLLER_H_
