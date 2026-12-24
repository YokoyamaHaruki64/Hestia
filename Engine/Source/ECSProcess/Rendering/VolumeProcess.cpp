/*=============================================================================

 File   : VolumeProcess.cpp
 Desc   : 使うVolumeを選び、設定をGraphicsへ提出する

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "ECSProcess/Rendering/VolumeProcess.h"

#include <algorithm>

#include "Asset/ScreenEffect.h"
#include "ECS/ECSSystem.h"
#include "ECS/Entity.h"
#include "Graphics/GraphicsSystem.h"

namespace Hestia
{
    namespace
    {
        // 名前で指した効果の宣言と、変えた値の置き場所
        struct EffectTarget
        {
            const ScreenEffect* effect = nullptr;
            PropertyValues* properties = nullptr;
            bool* enabled = nullptr;                    // ToneMap は止められないので nullptr
        };

        Volume* ResolveVolume(EntityHandle entity) noexcept
        {
            return ECSSystem::IsLive(entity) ? ECSSystem::GetComponent<Volume>(entity) : nullptr;
        }

        EffectTarget FindEffect(EntityHandle entity, std::string_view name) noexcept
        {
            auto* volume = ResolveVolume(entity);
            if (!volume)
                return {};
            for (auto* effects : { &volume->hdr, &volume->sdr })
            {
                for (auto& item : *effects)
                {
                    if (item.effect->name == name)
                        return { item.effect, &item.properties, &item.enabled };
                }
            }
            const auto* toneMap = GraphicsSystem::GetToneMap();
            return toneMap && toneMap->name == name ? EffectTarget{ toneMap, &volume->toneMap } : EffectTarget{};
        }

        void AddEffects(std::vector<ScreenEffectDraw>& draws, const std::vector<VolumeEffect>& effects)
        {
            for (const auto& item : effects)
                draws.push_back({ item.effect, item.enabled, item.properties.Pack(item.effect->layout) });
        }
    }

    void VolumeProcess::Run(std::size_t count, const Entity* entities, Read<Volume> volumes)
    {
        // Chunk の中で 1 つに絞り、ほかの Chunk との比較は提出先が行う。同じ priority なら先に処理したものを使う
        const Volume* best = nullptr;
        for (std::size_t index = 0; index < count; ++index)
        {
            if (entities[index].IsActive() && (!best || volumes[index].priority > best->priority))
                best = &volumes[index];
        }
        if (!best || !GraphicsSystem::AcceptsRenderSettings(best->priority))
            return;

        // 描画中に値が変わっても影響しないよう、設定をすべて値で写す
        RenderSettings settings;
        settings.ambientColor = best->ambient.GetScaled();

        // 並びの順に 1 本にまとめる。ToneMap は必ず 1 回実行する
        AddEffects(settings.effects, best->hdr);
        if (const auto* toneMap = GraphicsSystem::GetToneMap())
            settings.effects.push_back({ toneMap, true, best->toneMap.Pack(toneMap->layout) });
        AddEffects(settings.effects, best->sdr);
        GraphicsSystem::SubmitRenderSettings(std::move(settings), best->priority);
    }

    bool VolumeProcess::IsValid(EntityHandle entity) noexcept
    {
        return ResolveVolume(entity) != nullptr;
    }

    bool VolumeProcess::SetPriority(EntityHandle entity, std::int32_t priority) noexcept
    {
        auto* volume = ResolveVolume(entity);
        if (volume)
            volume->priority = priority;
        return volume != nullptr;
    }

    bool VolumeProcess::SetAmbient(EntityHandle entity, const HDRColor& color) noexcept
    {
        auto* volume = ResolveVolume(entity);
        if (volume)
            volume->ambient = color;
        return volume != nullptr;
    }

    bool VolumeProcess::SetEffectEnabled(EntityHandle entity, std::string_view effect, bool enabled) noexcept
    {
        const auto target = FindEffect(entity, effect);
        if (target.enabled)
            *target.enabled = enabled;
        return target.enabled != nullptr;
    }

    bool VolumeProcess::SetEffectProperty(EntityHandle entity, std::string_view effect, std::string_view name,
        const MaterialPropertyValue& value)
    {
        const auto target = FindEffect(entity, effect);
        const auto* desc = target.effect ? target.effect->layout.Find(name) : nullptr;
        if (!desc || desc->defaultValue.index() != value.index())
            return false;
        target.properties->Set(*desc, value);
        return true;
    }

    bool VolumeProcess::GetEffectProperty(EntityHandle entity, std::string_view effect, std::string_view name,
        MaterialPropertyValue& value)
    {
        const auto target = FindEffect(entity, effect);
        const auto* desc = target.effect ? target.effect->layout.Find(name) : nullptr;
        if (desc)
            value = target.properties->Get(*desc);
        return desc != nullptr;
    }
}
