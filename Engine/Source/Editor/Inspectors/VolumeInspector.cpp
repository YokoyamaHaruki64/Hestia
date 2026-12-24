/*=============================================================================

 File   : VolumeInspector.cpp
 Desc   : VolumeのInspector

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "ECSProcess/Rendering/VolumeProcess.h"

#include <algorithm>
#include <string>
#include <utility>

#include "Asset/AssetDB.h"
#include "Asset/AssetSystem.h"
#include "Editor/InspectorBuilder.h"
#include "Editor/Panel/MaterialPropertyField.h"
#include "Graphics/GraphicsSystem.h"

namespace Hestia
{
    namespace
    {
        // 効果を選ぶ一覧。ToneMap は必ず 1 回かかるので、選択肢に出さない
        bool DrawAddEffect(std::vector<VolumeEffect>& effects, bool isHDR)
        {
            if (ImGui::Button("Add Effect"))
                ImGui::OpenPopup("##AddEffect");
            if (!ImGui::BeginPopup("##AddEffect"))
                return false;

            bool added = false;
            bool empty = true;
            for (const auto& [guid, info] : AssetSystem::GetActiveDatabase()->GetEntries())
            {
                if (info.type != AssetType::ScreenEffect)
                    continue;
                const auto* effect = AssetSystem::Get(AssetSystem::Load<ScreenEffect>(guid));
                if (!effect || effect->IsHDR() != isHDR || effect == GraphicsSystem::GetToneMap() ||
                    std::ranges::contains(effects, effect, &VolumeEffect::effect))
                    continue;
                empty = false;
                if (ImGui::MenuItem(effect->name.c_str()))
                {
                    effects.push_back({ effect });
                    added = true;
                }
            }
            if (empty)
                ImGui::TextDisabled("No effects to add");
            ImGui::EndPopup();
            return added;
        }

        InspectorEditState DrawEffects(std::vector<VolumeEffect>& effects, bool isHDR, InspectorItemFlags flags)
        {
            // 描画中に並びを変えないよう、移動と削除は最後にまとめて行う
            const char* payload = isHDR ? "HESTIA_VOLUME_HDR" : "HESTIA_VOLUME_SDR";
            constexpr std::size_t NONE = static_cast<std::size_t>(-1);
            std::size_t removed = NONE;
            std::pair<std::size_t, std::size_t> moved{ NONE, NONE };
            InspectorEditState result;
            ImGui::BeginDisabled(IsReadOnly(flags));
            for (std::size_t index = 0; index < effects.size(); ++index)
            {
                auto& item = effects[index];
                const std::string name(item.effect->name);
                ImGui::PushID(name.c_str());
                result.changed |= ImGui::Checkbox("##Enabled", &item.enabled);
                ImGui::SameLine();
                const float buttonWidth = ImGui::GetFrameHeight();
                ImGui::SetNextItemAllowOverlap();
                const bool open = ImGui::TreeNodeEx(name.c_str(), ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_Framed);

                // 見出しをつかんで、同じ一覧の中だけで並べ替える
                if (ImGui::BeginDragDropSource())
                {
                    ImGui::SetDragDropPayload(payload, &index, sizeof(index));
                    ImGui::TextUnformatted(name.c_str());
                    ImGui::EndDragDropSource();
                }
                if (ImGui::BeginDragDropTarget())
                {
                    if (const auto* dropped = ImGui::AcceptDragDropPayload(payload))
                        moved = { *static_cast<const std::size_t*>(dropped->Data), index };
                    ImGui::EndDragDropTarget();
                }
                ImGui::SameLine(ImGui::GetContentRegionMax().x - buttonWidth);
                if (ImGui::SmallButton("x"))
                    removed = index;

                if (open)
                {
                    const auto edit = DrawPropertyValues(item.effect->layout, item.properties, flags);
                    result.changed |= edit.changed;
                    result.active |= edit.active;
                    ImGui::TreePop();
                }
                ImGui::PopID();
            }

            if (moved.first != NONE && moved.first != moved.second)
            {
                auto item = std::move(effects[moved.first]);
                effects.erase(effects.begin() + moved.first);
                effects.insert(effects.begin() + moved.second, std::move(item));
                result.changed = true;
            }
            else if (removed != NONE)
            {
                effects.erase(effects.begin() + removed);
                result.changed = true;
            }
            result.changed |= DrawAddEffect(effects, isHDR);
            ImGui::EndDisabled();
            return result;
        }
    }

    InspectorLayout VolumeProcess::BuildInspector(InspectorBuilder builder)
    {
        builder
            .Property<&Volume::priority>("Priority")
            .Header("Lighting")
            .Property<&Volume::ambient>("Ambient")
            .Header("HDR")
            .Property<&Volume::hdr>("HDR")
                .Custom([](EntityHandle, const char*, std::vector<VolumeEffect>& value, InspectorItemFlags flags)
                {
                    return DrawEffects(value, true, flags);
                })
            .Header("Tone Map")
            .Property<&Volume::toneMap>("Tone Map")
                .Custom([](EntityHandle, const char*, PropertyValues& value, InspectorItemFlags flags)
                {
                    const auto* effect = GraphicsSystem::GetToneMap();
                    return effect ? DrawPropertyValues(effect->layout, value, flags) : InspectorEditState{};
                })
            .Header("SDR")
            .Property<&Volume::sdr>("SDR")
                .Custom([](EntityHandle, const char*, std::vector<VolumeEffect>& value, InspectorItemFlags flags)
                {
                    return DrawEffects(value, false, flags);
                });
        return builder.Build();
    }
}
