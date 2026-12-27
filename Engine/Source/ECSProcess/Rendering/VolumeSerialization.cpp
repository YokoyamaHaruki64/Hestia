/*=============================================================================

 File   : VolumeSerialization.cpp
 Desc   : Volumeの効果の一覧と値の保存・復元

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "ECSComponents/Rendering/Volume.h"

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
        SerializedValue EncodeEffects(const std::vector<VolumeEffect>& effects)
        {
            SerializedValue::Array items;
            for (const auto& item : effects)
            {
                items.push_back({ SerializedValue::Map{
                    { "shader", { AssetSystem::GetReference(item.effect->handle) } },
                    { "enabled", { item.enabled } },
                    { "properties", { item.properties.Save("Volume " + item.effect->name) } } } });
            }
            return { std::move(items) };
        }

        // 保存した一覧で置き換える。読めない効果と、入れる一覧が違う効果は外す
        bool SetEffects(EntityHandle entity, std::vector<VolumeEffect> Volume::* member, const SerializedValue& value, bool isHDR)
        {
            auto* volume = ECSSystem::GetComponent<Volume>(entity);
            const auto* items = std::get_if<SerializedValue::Array>(&value.value);
            if (!volume || !items)
                return false;

            auto& effects = volume->*member;
            effects.clear();
            for (const auto& item : *items)
            {
                const auto* fields = std::get_if<SerializedValue::Map>(&item.value);
                const auto* guid = fields ? FindField<AssetGuid>(*fields, "shader") : nullptr;
                const auto* effect = guid && *guid ? AssetSystem::Get(AssetSystem::Load<ScreenEffect>(*guid)) : nullptr;
                if (!effect || effect->IsHDR() != isHDR)
                {
                    Logger::Error("Volume: removed a screen effect that could not be resolved for this list");
                    continue;
                }

                auto& added = effects.emplace_back(effect);
                if (const auto* enabled = FindField<bool>(*fields, "enabled"))
                    added.enabled = *enabled;
                if (const auto* properties = FindField<SerializedValue::Map>(*fields, "properties"))
                    added.properties.Load(*properties, effect->layout, "Volume " + effect->name);
            }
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
        return { ECSSystem::GetComponent<Volume>(entity)->toneMap.Save("Volume ToneMap") };
    }

    bool Volume::SetToneMap(EntityHandle entity, const SerializedValue& value)
    {
        auto* volume = ECSSystem::GetComponent<Volume>(entity);
        const auto* fields = std::get_if<SerializedValue::Map>(&value.value);
        if (!volume || !fields)
            return false;
        if (const auto* effect = GraphicsSystem::GetToneMap())
            volume->toneMap.Load(*fields, effect->layout, "Volume ToneMap");
        return true;
    }
}
