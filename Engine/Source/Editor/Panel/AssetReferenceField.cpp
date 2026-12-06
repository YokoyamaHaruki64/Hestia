/*=============================================================================

 File   : AssetReferenceField.cpp
 Desc   : Asset の参照欄とドラッグ＆ドロップを扱う

------------------------------------------------------------------------------

 Date   : 2026/12/06
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Editor/Panel/AssetReferenceField.h"

#include <algorithm>
#include <cstring>
#include <string>
#include "Asset/AssetMetadata.h"
#include "Asset/AssetSystem.h"
#include "Editor/Editor.h"

namespace Hestia
{
    // 呼び出し元で現在の ImGui アイテムをドロップ先にしてから、受け付ける型を照合する
    AssetGuid AcceptAssetDrop(AssetType expected)
    {
        const auto* database = AssetSystem::GetActiveDatabase();
        const auto* payload = ImGui::GetDragDropPayload();
        if (!database || !payload || !payload->IsDataType(ASSET_PAYLOAD) ||
            payload->DataSize != sizeof(AssetGuid))
            return {};

        AssetGuid dropped;
        std::memcpy(&dropped, payload->Data, sizeof(dropped));
        const auto* asset = database->FindByGuid(dropped);
        return asset && asset->m_type == expected && ImGui::AcceptDragDropPayload(ASSET_PAYLOAD) ?
            dropped : AssetGuid{};
    }

    bool DrawAssetReference(AssetGuid& guid, AssetType expected, bool editable, bool clearable, Editor* editor)
    {
        const auto* database = AssetSystem::GetActiveDatabase();
        // パスを後ろから表示し、文字が欠けるときもファイル名側を見せる
        const auto* info = guid && database ? database->FindByGuid(guid) : nullptr;
        const auto& style = ImGui::GetStyle();
        const float clear = ImGui::GetFrameHeight();
        const bool canClear = editable && clearable && guid;
        const bool canOpen = editor && expected == AssetType::Material && info && info->m_type == expected;
        const float openWidth = ImGui::CalcTextSize("Open").x + style.FramePadding.x * 2.0f;
        const float width = std::max(1.0f, ImGui::GetContentRegionAvail().x -
            (canClear ? clear + style.ItemSpacing.x : 0.0f) -
            (canOpen ? openWidth + style.ItemSpacing.x : 0.0f));
        const std::string full = info ? info->m_path : guid ? "Missing Asset" : "None";
        const float maxTextWidth = width - style.FramePadding.x * 2.0f;
        std::string display = full;
        if (ImGui::CalcTextSize(display.c_str()).x > maxTextWidth)
        {
            constexpr auto prefix = "...";
            const float available = maxTextWidth - ImGui::CalcTextSize(prefix).x;
            const char* suffix = full.c_str();
            while (*suffix && ImGui::CalcTextSize(suffix).x > available)
            {
                ++suffix;
                while ((static_cast<unsigned char>(*suffix) & 0xc0) == 0x80)
                    ++suffix;
            }
            display = prefix + std::string(suffix);
        }

        ImGui::Button("##AssetRef", { width, clear });
        const auto min = ImGui::GetItemRectMin();
        const auto max = ImGui::GetItemRectMax();
        auto* draw = ImGui::GetWindowDrawList();
        draw->PushClipRect(min, max, true);
        draw->AddText({ min.x + style.FramePadding.x, min.y + style.FramePadding.y },
            ImGui::GetColorU32(ImGuiCol_Text), display.c_str());
        draw->PopClipRect();
        ImGui::SetItemTooltip("%s", !info && guid ? AssetMetadata::FormatGuid(guid).c_str() : full.c_str());

        // 型が一致する受け入れ先だけをドラッグ中にハイライトする
        auto updated = guid;
        if (editable && database && ImGui::BeginDragDropTarget())
        {
            if (const auto dropped = AcceptAssetDrop(expected))
                updated = dropped;
            ImGui::EndDragDropTarget();
        }
        if (canClear)
        {
            ImGui::SameLine();
            if (ImGui::Button("\xc3\x97", { clear, clear }))
                updated = {};
        }

        if (canOpen)
        {
            ImGui::SameLine();
            if (ImGui::Button("Open"))
                editor->OpenMaterial(guid);
        }

        if (updated == guid)
            return false;
        guid = updated;
        return true;
    }
}
