/*=============================================================================

 File   : VolumeSerialization.cpp
 Desc   : Volumeの効果の一覧と値の保存・復元

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "ECSComponents/Rendering/Volume.h"

#include <algorithm>
#include <optional>
#include <string>

#include "Asset/AssetSystem.h"
#include "Asset/ScreenEffect.h"
#include "ECS/ECSSystem.h"
#include "Graphics/GraphicsSystem.h"
#include "Log/Logger.h"

namespace Hestia
{
    namespace
    {
        // 使えない値は、ログに残してそれだけを外す
        void LogIgnored(std::string_view action, const std::vector<std::string>& names)
        {
            for (const auto& name : names)
                Logger::Error("Volume: could not " + std::string(action) + " the effect property '" + name + "'");
        }

        SerializedValue EncodeProperties(const PropertyValues& properties)
        {
            std::vector<std::string> failed;
            auto fields = properties.Save(failed);
            LogIgnored("save", failed);
            return { std::move(fields) };
        }

        void DecodeProperties(const SerializedValue::Map& fields, const ScreenEffect& effect, PropertyValues& properties)
        {
            std::vector<std::string> failed;
            properties.Load(fields, effect.layout, failed);
            LogIgnored("load", failed);
        }

        const SerializedValue* FindField(const SerializedValue::Map& fields, std::string_view name)
        {
            const auto found = std::ranges::find(fields, name, &SerializedField::name);
            return found != fields.end() ? &found->value : nullptr;
        }

        SerializedValue EncodeEffects(const std::vector<VolumeEffect>& effects)
        {
            SerializedValue::Array items;
            for (const auto& item : effects)
            {
                items.push_back({ SerializedValue::Map{
                    { "shader", { AssetSystem::GetReference(item.effect->handle) } },
                    { "enabled", { item.enabled } },
                    { "properties", EncodeProperties(item.properties) } } });
            }
            return { std::move(items) };
        }

        std::optional<std::vector<VolumeEffect>> DecodeEffects(const SerializedValue& value, bool isHDR)
        {
            const auto* items = std::get_if<SerializedValue::Array>(&value.value);
            if (!items)
                return std::nullopt;

            std::vector<VolumeEffect> effects;
            for (const auto& item : *items)
            {
                const auto* fields = std::get_if<SerializedValue::Map>(&item.value);
                const auto* shader = fields ? FindField(*fields, "shader") : nullptr;
                const auto* guid = shader ? std::get_if<AssetGuid>(&shader->value) : nullptr;
                const auto* effect = guid && *guid ? AssetSystem::Get(AssetSystem::Load<ScreenEffect>(*guid)) : nullptr;
                if (!effect || effect->IsHDR() != isHDR)
                {
                    Logger::Error("Volume: removed a screen effect that could not be resolved for this list");
                    continue;
                }

                VolumeEffect result{ effect };
                const auto* enabled = FindField(*fields, "enabled");
                if (const auto* flag = enabled ? std::get_if<bool>(&enabled->value) : nullptr)
                    result.enabled = *flag;
                const auto* properties = FindField(*fields, "properties");
                if (const auto* map = properties ? std::get_if<SerializedValue::Map>(&properties->value) : nullptr)
                    DecodeProperties(*map, *effect, result.properties);
                effects.push_back(std::move(result));
            }
            return effects;
        }

        bool SetEffects(EntityHandle entity, std::vector<VolumeEffect> Volume::* member, const SerializedValue& value, bool isHDR)
        {
            auto* volume = ECSSystem::GetComponent<Volume>(entity);
            auto effects = DecodeEffects(value, isHDR);
            if (!volume || !effects)
                return false;
            volume->*member = std::move(*effects);
            return true;
        }
    }

    SerializedValue Volume::GetHDR(EntityHandle entity)
    {
        return EncodeEffects(ECSSystem::GetComponent<Volume>(entity)->hdr);
    }

    bool Volume::SetHDR(EntityHandle entity, const SerializedValue& value)
    {
        return SetEffects(entity, &Volume::hdr, value, true);
    }

    SerializedValue Volume::GetSDR(EntityHandle entity)
    {
        return EncodeEffects(ECSSystem::GetComponent<Volume>(entity)->sdr);
    }

    bool Volume::SetSDR(EntityHandle entity, const SerializedValue& value)
    {
        return SetEffects(entity, &Volume::sdr, value, false);
    }

    SerializedValue Volume::GetToneMap(EntityHandle entity)
    {
        return EncodeProperties(ECSSystem::GetComponent<Volume>(entity)->toneMap);
    }

    bool Volume::SetToneMap(EntityHandle entity, const SerializedValue& value)
    {
        auto* volume = ECSSystem::GetComponent<Volume>(entity);
        const auto* fields = std::get_if<SerializedValue::Map>(&value.value);
        const auto* effect = GraphicsSystem::GetToneMap();
        if (!volume || !fields)
            return false;
        if (effect)
            DecodeProperties(*fields, *effect, volume->toneMap);
        return true;
    }
}
