/*=============================================================================

 File   : InspectorWindow.cpp
 Desc   : 選択 Entity の設定を表示して、編集コマンドを発行する

------------------------------------------------------------------------------

 Date   : 2026/12/06
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Editor/Panel/InspectorWindow.h"

#include <algorithm>
#include <array>
#include <memory>
#include <numbers>
#include <type_traits>
#include <utility>
#include "Editor/Command/EditorCommandHistory.h"
#include "Editor/Command/EntityEditCommands.h"
#include "Editor/Editor.h"
#include "Editor/ImGuiUtil.h"
#include "Editor/InspectorBuilder.h"
#include "Editor/InspectorUI.h"
#include "Editor/Panel/AssetReferenceField.h"
#include "Engine/Include/API/GameRuntimeAPI.h"
#include "Engine/Include/API/ScriptFieldValue.h"
#include "ECS/Component.h"
#include "ECS/ECSSystem.h"
#include "Scene/SceneSystem.h"
#include "Serialize/SerializeFields.h"
#include "Asset/AssetMetadata.h"
#include "Utility/Include/StringUtils.h"
#include "Utility/Include/Math/Quaternion.h"
#include "Utility/Include/Color.h"
#include "imgui_internal.h"

namespace Hestia
{
    namespace
    {
        // 検索欄は Popup に置き、候補だけを Child のスクロール領域に収める
        void DrawAddPopup(const char* popup, auto& search, auto drawResults)
        {
            if (!ImGui::BeginPopup(popup))
                return;

            if (ImGui::IsWindowAppearing())
                ImGui::SetKeyboardFocusHere();
            ImGui::SetNextItemWidth(240.0f);
            ImGui::InputTextWithHint("##Search", "Search", search.data(), search.size());
            bool selected = false;
            if (ImGui::BeginChild("##Results", { 240.0f, ImGui::GetTextLineHeightWithSpacing() * 8.0f }))
                selected = drawResults(ToLowerAscii(search.data()));
            ImGui::EndChild();
            if (selected)
                ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }

        struct DrawReadOnlyValueVisitor
        {
            void operator()(bool item) const { ImGui::TextUnformatted(item ? "true" : "false"); }
            void operator()(int64_t item) const { ImGui::Text("%lld", static_cast<long long>(item)); }
            void operator()(uint64_t item) const { ImGui::Text("%llu", static_cast<unsigned long long>(item)); }
            void operator()(double item) const { ImGui::Text("%.6g", item); }
            void operator()(const std::string& item) const
            {
                ImGui::TextUnformatted(item.data(), item.data() + item.size());
            }
            void operator()(const AssetGuid& item) const
            {
                if (item)
                    ImGui::TextUnformatted(AssetMetadata::FormatGuid(item).c_str());
                else
                    ImGui::TextUnformatted("None");
            }
            void operator()(const SerializedValue::Array& items) const
            {
                if (!ImGui::TreeNode("Items", "%zu items", items.size()))
                    return;
                for (std::size_t index = 0; index < items.size(); ++index)
                {
                    ImGui::PushID(static_cast<int>(index));
                    std::visit(*this, items[index].m_value);
                    ImGui::PopID();
                }
                ImGui::TreePop();
            }
        };

        bool DrawAssetValue(Editor& editor, AssetType expected, SerializedValue& value, bool editable)
        {
            if (auto* guid = std::get_if<AssetGuid>(&value.m_value))
                return DrawAssetReference(*guid, expected, editable, true, &editor);

            // Material 配列は既存の並びを保ち、選んだスロットの値だけを変更する
            bool changed = false;
            if (auto* slots = std::get_if<SerializedValue::Array>(&value.m_value))
            {
                for (std::size_t i = 0; i < slots->size(); ++i)
                {
                    ImGui::PushID(static_cast<int>(i));
                    ImGui::Text("Slot %zu", i);
                    changed |= DrawAssetReference(std::get<AssetGuid>((*slots)[i].m_value), expected, editable, true, &editor);
                    ImGui::PopID();
                }
                if (editable)
                {
                    // 未設定の描画 Component からも、ドロップで最初の Slot を設定できる
                    ImGui::PushID(static_cast<int>(slots->size()));
                    ImGui::Text("Slot %zu", slots->size());
                    AssetGuid next;
                    if (DrawAssetReference(next, expected, editable, true, &editor))
                    {
                        slots->push_back(SerializedValue{ next });
                        changed = true;
                    }
                    ImGui::PopID();
                }
            }
            return changed;
        }

        bool DrawScriptVector(const InspectorUI::PropertyRowLayout& row, float* values, std::size_t count,
            const char* format, ImGuiInputTextFlags flags)
        {
            static constexpr std::array labels{ "X", "Y", "Z", "W" };
            const float labelSpacing = ImGui::GetStyle().ItemInnerSpacing.x;
            bool changed = false;
            for (std::size_t index = 0; index < count; ++index)
            {
                const float cellX = row.m_valuePosition.x + static_cast<float>(index) *
                    (row.m_cellWidth + row.m_cellSpacing);
                ImGui::SetCursorScreenPos({ cellX, row.m_valuePosition.y });
                ImGui::PushID(static_cast<int>(index));
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(labels[index]);
                ImGui::SameLine(0.0f, labelSpacing);
                const float inputWidth = std::max(1.0f, row.m_cellWidth - ImGui::CalcTextSize(labels[index]).x -
                    labelSpacing);
                ImGui::SetNextItemWidth(inputWidth);
                changed |= ImGui::InputFloat("##Value", &values[index], 0.0f, 0.0f, format, flags);
                ImGui::PopID();
            }
            return changed;
        }

        struct DrawScriptValueVisitor
        {
            static constexpr auto INPUT_FLAGS = ImGuiInputTextFlags_EnterReturnsTrue;
            const InspectorUI::PropertyRowLayout& m_row;

            bool operator()(bool& item) const { return ImGui::Checkbox("##Value", &item); }
            bool operator()(int64_t& item) const
            {
                ImGui::SetNextItemWidth(m_row.m_cellWidth);
                return ImGui::InputScalar("##Value", ImGuiDataType_S64, &item, nullptr, nullptr, nullptr, INPUT_FLAGS);
            }
            bool operator()(uint64_t& item) const
            {
                ImGui::SetNextItemWidth(m_row.m_cellWidth);
                return ImGui::InputScalar("##Value", ImGuiDataType_U64, &item, nullptr, nullptr, nullptr, INPUT_FLAGS);
            }
            bool operator()(double& item) const
            {
                ImGui::SetNextItemWidth(m_row.m_cellWidth);
                return ImGui::InputScalar("##Value", ImGuiDataType_Double, &item, nullptr, nullptr, "%.6g", INPUT_FLAGS);
            }
            bool operator()(std::string& item) const
            {
                ImGui::SetNextItemWidth(m_row.m_valueWidth);
                return ImGuiUtil::InputText("##Value", item, INPUT_FLAGS);
            }
            bool operator()(const AssetGuid& item) const
            {
                DrawReadOnlyValueVisitor{}(item);
                return false;
            }
            bool operator()(SerializedValue::Array& items) const
            {
                bool changed = false;
                if (ImGui::TreeNode("Items", "%zu items", items.size()))
                {
                    for (std::size_t index = 0; index < items.size(); ++index)
                    {
                        ImGui::PushID(static_cast<int>(index));
                        ImGui::Text("%zu", index);
                        ImGui::SameLine();
                        changed |= std::visit(*this, items[index].m_value);
                        ImGui::PopID();
                    }
                    ImGui::TreePop();
                }
                return changed;
            }
        };

        bool DrawEditableScriptField(InspectorFieldKind kind, SerializedValue& value,
            const InspectorUI::PropertyRowLayout& row)
        {
            if (kind == InspectorFieldKind::Default)
                return std::visit(DrawScriptValueVisitor{ row }, value.m_value);

            constexpr auto flags = DrawScriptValueVisitor::INPUT_FLAGS;
            if (kind == InspectorFieldKind::Quaternion)
            {
                constexpr float degreesPerRadian = 180.0f / std::numbers::pi_v<float>;
                const auto euler = SerializeDetail::FromSerializedValue<Quaternion>(value)->QuatToEuler() * degreesPerRadian;
                float axes[]{ euler.x, euler.y, euler.z };
                if (!DrawScriptVector(row, axes, 3, "%.3f deg", flags))
                    return false;
                value = SerializeDetail::ToSerializedValue(
                    Quaternion::EulerToQuat(Vector3{ axes[0], axes[1], axes[2] } / degreesPerRadian));
                return true;
            }

            auto& items = std::get<SerializedValue::Array>(value.m_value);
            float axes[4]{};
            for (std::size_t index = 0; index < items.size(); ++index)
                axes[index] = static_cast<float>(std::get<double>(items[index].m_value));

            bool changed = false;
            switch (kind)
            {
            case InspectorFieldKind::Vector2: changed = DrawScriptVector(row, axes, 2, "%.3f", flags); break;
            case InspectorFieldKind::Vector3: changed = DrawScriptVector(row, axes, 3, "%.3f", flags); break;
            case InspectorFieldKind::Vector4: changed = DrawScriptVector(row, axes, 4, "%.3f", flags); break;
            case InspectorFieldKind::Color:
                ImGui::SetNextItemWidth(row.m_valueWidth);
                changed = ImGui::ColorEdit4("##Value", axes);
                break;
            default: return false;
            }
            if (changed)
            {
                for (std::size_t index = 0; index < items.size(); ++index)
                    items[index].m_value = static_cast<double>(axes[index]);
            }
            return changed;
        }
    }

    InspectorWindow::InspectorWindow() : EditorWindow(EditorWindowKind::Inspector, "Inspector")
    {
        InspectorBuilder builder;
        builder.Property<&Name::m_value>("Name")
            .Property<&Tag::m_value>("Tag")
            .Property<&Layer::m_value>("Layer");
        m_commonLayout = builder.Build();
    }

    void InspectorWindow::Draw(Editor& editor, EntityHandle entity, EditorCommandHistory& commands,
        const GameRuntimeAPI* scriptAPI, void* scriptRuntime, bool editing, bool sceneEditing)
    {
        if (m_entity != entity)
        {
            Reset();
            m_entity = entity;
        }

        const auto* viewport = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos({ viewport->WorkPos.x + viewport->WorkSize.x - 364.0f,
            viewport->WorkPos.y + 24.0f }, ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize({ 340.0f, 520.0f }, ImGuiCond_FirstUseEver);
        if (Begin())
        {
            ImGui::BeginDisabled(!editing);

            ImGui::BeginDisabled(!commands.CanUndo());
            if (ImGui::Button("Undo"))
                commands.RequestUndo();
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::BeginDisabled(!commands.CanRedo());
            if (ImGui::Button("Redo"))
                commands.RequestRedo();
            ImGui::EndDisabled();
            if (!commands.GetStatus().empty())
                ImGui::TextWrapped("%s", commands.GetStatus().c_str());
            ImGui::Separator();

            if (entity.IsValid())
                DrawEntity(editor, entity, commands, scriptAPI, scriptRuntime, sceneEditing);
            else
                ImGui::TextDisabled("No Entity selected");
            ImGui::EndDisabled();
        }
        ImGui::End();
    }

    void InspectorWindow::Reset()
    {
        m_entity = {};
        m_addSearch.fill('\0');
    }

    void InspectorWindow::DrawEntity(Editor& editor, EntityHandle entity, EditorCommandHistory& commands,
        const GameRuntimeAPI* scriptAPI, void* scriptRuntime, bool sceneEditing)
    {
        const auto* slot = ECSSystem::GetLiveEntitySlot(entity);
        if (slot == nullptr)
            return;

        // 選択を変えたフレームに別 Entity の入力欄へ編集状態を持ち越さない
        ImGui::PushID(static_cast<int>(entity.m_index));
        ImGui::PushID(static_cast<int>(entity.m_generation));

        // Checkbox の内部ラベルは共通なので、項目ごとに ID を分ける
        ImGui::PushID("Active");
        bool active = slot->m_chunk->GetEntity(slot->m_row)->IsActive();
        if (InspectorUI::Checkbox("Active", active, nullptr, InspectorItemFlags::None).m_changed)
            commands.EnqueueSceneEdit(std::make_unique<SetEntityActiveCmd>(entity, active));
        ImGui::PopID();

        ImGui::PushID("Static");
        bool isStatic = ECSSystem::IsStatic(entity);
        if (InspectorUI::Checkbox("Static", isStatic, nullptr, InspectorItemFlags::None).m_changed)
            commands.EnqueueSceneEdit(std::make_unique<SetEntityStaticCmd>(entity, isStatic));
        ImGui::PopID();

        // Entity の共通設定も型付き Layout で描画する
        m_commonLayout.DrawUI(entity, commands);

        // 選択中の Entity の Archetype に一致する Process のうち、定義された Layout を描画する
        for (const auto process : slot->m_archetype->GetMatchingProcesses())
        {
            auto* inspector = editor.FindProcessInspector(process);
            if (!inspector || inspector->m_layout.IsEmpty())
                continue;

            ImGui::PushID(static_cast<int>(process.m_index));
            const bool expanded = ImGui::CollapsingHeader(inspector->m_name.c_str(), ImGuiTreeNodeFlags_DefaultOpen);
            if (sceneEditing && ImGui::BeginPopupContextItem("##ProcessActions"))
            {
                // 見出しの開閉にかかわらず、現在の共有関係から削除可否を表示する
                using Status = EditorProcessRemoval::Status;
                const char* reason = nullptr;
                switch (ECSSystem::GetEditorProcessRemoval(entity, process).m_status)
                {
                case Status::Available:
                    break;
                case Status::RequiredOrShared:
                    reason = "Required components are permanent or used by another process.";
                    break;
                case Status::CannotCapture:
                    reason = "A component cannot be copied for Undo.";
                    break;
                case Status::Unavailable:
                    reason = "This process is no longer available on the entity.";
                    break;
                }
                if (ImGui::MenuItem("Remove", nullptr, false, reason == nullptr))
                    commands.EnqueueSceneEdit(std::make_unique<RemoveProcessCmd>(entity, process), "Remove Process");
                if (reason && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("%s", reason);
                ImGui::EndPopup();
            }
            if (expanded)
                inspector->m_layout.DrawUI(entity, commands);
            ImGui::PopID();
        }

        if (scriptAPI)
        {
            DrawScripts(editor, entity, commands, *scriptAPI, scriptRuntime, sceneEditing);
            if (sceneEditing)
                DrawAddActions(entity, commands, *scriptAPI, scriptRuntime);
        }
        ImGui::PopID();
        ImGui::PopID();
    }

    void InspectorWindow::DrawScripts(Editor& editor, EntityHandle entity, EditorCommandHistory& commands,
        const GameRuntimeAPI& api, void* runtime, bool sceneEditing)
    {
        // 選択中の Entity だけを照会し、DLL が借用する値は変更コマンドにコピーする
        struct DrawContext
        {
            Editor& m_editor;
            EditorCommandHistory& m_commands;
            const GameRuntimeAPI& m_api;
            void* m_runtime;
            bool m_sceneEditing;
        } context{ editor, commands, api, runtime, sceneEditing };
        api.QueryAttachedScripts(runtime, &entity, 1, ScriptQueryMode::All, &context,
            [](void* context, EntityHandle entity, AssetGuid guid, std::string_view className,
                const ScriptFieldValue* fields, std::size_t count)
            {
                auto& draw = *static_cast<DrawContext*>(context);
                const auto id = AssetMetadata::FormatGuid(guid);
                const std::string label = className.empty() ? id : std::string(className);
                ImGui::PushID(id.c_str());
                const bool expanded = ImGui::CollapsingHeader(label.c_str(), ImGuiTreeNodeFlags_DefaultOpen);
                if (draw.m_sceneEditing && ImGui::BeginPopupContextItem("##ScriptActions"))
                {
                    if (ImGui::MenuItem("Remove"))
                    {
                        draw.m_commands.EnqueueSceneEdit(std::make_unique<RemoveScriptCmd>(
                            draw.m_api, draw.m_runtime, entity, guid), "Remove Script");
                    }
                    ImGui::EndPopup();
                }
                if (expanded)
                {
                    for (std::size_t index = 0; index < count; ++index)
                    {
                        const auto& field = fields[index];
                        if (field.m_options.m_mode == InspectorMode::Hide)
                            continue;

                        const auto name = field.m_name;
                        ImGui::PushID(name.data(), name.data() + name.size());
                        const auto row = InspectorUI::BeginPropertyRow(name);
                        ImGui::SetCursorScreenPos(row.m_valuePosition);
                        if (field.m_assetType != AssetType::None || field.m_options.m_mode == InspectorMode::Editable)
                        {
                            auto value = field.m_value;
                            const bool editable = field.m_options.m_mode == InspectorMode::Editable &&
                                row.m_editable;
                            const bool changed = field.m_assetType == AssetType::None
                                ? DrawEditableScriptField(field.m_kind, value, row)
                                : DrawAssetValue(draw.m_editor, field.m_assetType, value, editable);
                            if (changed)
                            {
                                draw.m_commands.EnqueueSceneEdit(std::make_unique<SetScriptFieldCmd>(
                                    draw.m_api, draw.m_runtime, entity, guid, std::string(name), std::move(value)));
                            }
                        }
                        else
                            std::visit(DrawReadOnlyValueVisitor{}, field.m_value.m_value);
                        InspectorUI::EndPropertyRow();
                        ImGui::PopID();
                    }
                }
                ImGui::PopID();
            });

        for (const auto guid : SceneSystem::GetMissingScriptGuids(entity))
            ImGui::TextDisabled("Missing Script (%s)", AssetMetadata::FormatGuid(guid).c_str());
    }

    void InspectorWindow::DrawAddActions(EntityHandle entity, EditorCommandHistory& commands,
        const GameRuntimeAPI& api, void* runtime)
    {
        ImGui::Separator();
        if (ImGui::Button("Add Process"))
        {
            m_addSearch.fill('\0');
            ImGui::OpenPopup("Add Process");
        }
        DrawAddPopup("Add Process", m_addSearch, [&](const std::string& search)
        {
            for (const auto& process : ECSSystem::GetEditorProcesses())
            {
                if (!ToLowerAscii(process.m_name).contains(search))
                    continue;
                ImGui::PushID(static_cast<int>(process.m_handle.m_index));
                const bool selected = ImGui::Selectable(std::string(process.m_name).c_str());
                ImGui::PopID();
                if (selected)
                {
                    commands.EnqueueSceneEdit(std::make_unique<AddProcessCmd>(entity, process.m_handle), "Add Process");
                    return true;
                }
            }
            return false;
        });

        ImGui::SameLine();
        if (ImGui::Button("Add Script"))
        {
            m_addSearch.fill('\0');
            ImGui::OpenPopup("Add Script");
        }

        // ドロップと候補選択は同じ GUID の追加要求に合流させる
        AssetGuid selectedScript;
        if (ImGui::BeginDragDropTarget())
        {
            selectedScript = AcceptAssetDrop(AssetType::Script);
            if (selectedScript)
                ImGui::SetWindowFocus();
            ImGui::EndDragDropTarget();
        }
        DrawAddPopup("Add Script", m_addSearch, [&](const std::string& search)
        {
            struct Selection { const std::string& m_search; AssetGuid& m_guid; } selection{ search, selectedScript };
            api.QueryRegisteredScripts(runtime, &selection, [](void* context, AssetGuid guid, std::string_view name)
            {
                auto& result = *static_cast<Selection*>(context);
                if (name.empty() || !ToLowerAscii(name).contains(result.m_search))
                    return;
                ImGui::PushID(AssetMetadata::FormatGuid(guid).c_str());
                if (ImGui::Selectable(std::string(name).c_str()))
                    result.m_guid = guid;
                ImGui::PopID();
            });
            return static_cast<bool>(selectedScript);
        });
        if (selectedScript)
            commands.EnqueueSceneEdit(std::make_unique<AddScriptCmd>(api, runtime, entity, selectedScript), "Add Script");
    }
}
