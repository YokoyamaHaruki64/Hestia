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
#include <iterator>
#include <memory>
#include <numbers>
#include <type_traits>
#include <utility>
#include "Editor/Command/EditorCommandHistory.h"
#include "Editor/Command/EntityEditCommands.h"
#include "Editor/Editor.h"
#include "Editor/ImGuiUtil.h"
#include "Editor/Panel/AssetReferenceField.h"
#include "Engine/Include/API/GameRuntimeAPI.h"
#include "Engine/Include/API/ScriptFieldValue.h"
#include "ECS/ECSSystem.h"
#include "Scene/SceneSystem.h"
#include "Asset/AssetMetadata.h"
#include "UI/UIData.h"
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

        struct DrawScriptValueVisitor
        {
            static constexpr auto INPUT_FLAGS = ImGuiInputTextFlags_EnterReturnsTrue;

            bool operator()(bool& item) const { return ImGui::Checkbox("##Value", &item); }
            bool operator()(int64_t& item) const
            {
                return ImGui::InputScalar("##Value", ImGuiDataType_S64, &item, nullptr, nullptr, nullptr, INPUT_FLAGS);
            }
            bool operator()(uint64_t& item) const
            {
                return ImGui::InputScalar("##Value", ImGuiDataType_U64, &item, nullptr, nullptr, nullptr, INPUT_FLAGS);
            }
            bool operator()(double& item) const
            {
                return ImGui::InputScalar("##Value", ImGuiDataType_Double, &item, nullptr, nullptr, "%.6g", INPUT_FLAGS);
            }
            bool operator()(std::string& item) const
            {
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

        bool DrawEditableScriptField(InspectorFieldKind kind, SerializedValue& value)
        {
            if (kind == InspectorFieldKind::Default)
                return std::visit(DrawScriptValueVisitor{}, value.m_value);

            constexpr auto flags = DrawScriptValueVisitor::INPUT_FLAGS;
            if (kind == InspectorFieldKind::Quaternion)
            {
                constexpr float degreesPerRadian = 180.0f / std::numbers::pi_v<float>;
                const auto euler = SerializeDetail::FromSerializedValue<Quaternion>(value)->QuatToEuler() * degreesPerRadian;
                float axes[]{ euler.x, euler.y, euler.z };
                if (!ImGui::InputFloat3("##Value", axes, "%.3f deg", flags))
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
            case InspectorFieldKind::Vector2: changed = ImGui::InputFloat2("##Value", axes, "%.3f", flags); break;
            case InspectorFieldKind::Vector3: changed = ImGui::InputFloat3("##Value", axes, "%.3f", flags); break;
            case InspectorFieldKind::Vector4: changed = ImGui::InputFloat4("##Value", axes, "%.3f", flags); break;
            case InspectorFieldKind::Color:   changed = ImGui::ColorEdit4("##Value", axes); break;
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

    void InspectorWindow::Draw(Editor& editor, EntityHandle entity, EditorCommandHistory& commands,
        const GameRuntimeAPI* scriptAPI, void* scriptRuntime, bool editing, bool sceneEditing)
    {
        if (m_entity != entity)
        {
            Reset();
            m_entity = entity;
        }

        // 選択や開閉で入力欄が消えた場合も作業値を持ち越さない
        m_textDrawn = false;
        m_numericDrawn = false;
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

        if (!m_textDrawn)
            m_textEdit.reset();
        if (!m_numericDrawn)
            m_numericEdit.reset();
    }

    void InspectorWindow::Reset()
    {
        m_entity = {};
        m_textEdit.reset();
        m_numericEdit.reset();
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
        bool active = slot->m_chunk->GetEntity(slot->m_row)->IsActive();
        if (ImGui::Checkbox("Active", &active))
            commands.EnqueueSceneEdit(std::make_unique<SetEntityActiveCmd>(entity, active));

        // Signature と Layout の順序は一致するため、その行の Column を順に参照する
        const auto& types = slot->m_archetype->GetSignature().m_types;
        const auto& columns = slot->m_archetype->GetLayout().m_components;
        for (std::size_t column = 0; column < types.size(); ++column)
        {
            const auto componentType = types[column];
            const auto& component = *columns[column].m_info;
            if (std::ranges::none_of(component.serializeFields, [](const auto& field)
            {
                return field.inspectorMode != InspectorFieldMode::HideInspector;
            }))
                continue;
            if (!ImGui::CollapsingHeader(component.name.c_str(), ImGuiTreeNodeFlags_DefaultOpen))
                continue;
            ImGui::PushID(component.name.c_str());
            const void* data = slot->m_chunk->GetElement(column, slot->m_row);
            for (std::size_t fieldIndex = 0; fieldIndex < component.serializeFields.size(); ++fieldIndex)
            {
                const auto& field = component.serializeFields[fieldIndex];
                if (field.inspectorMode == InspectorFieldMode::HideInspector)
                    continue;
                auto current = field.ReadForInspector(data, entity);
                ImGui::PushID(static_cast<int>(fieldIndex));
                ImGui::TextUnformatted(field.name.data(), field.name.data() + field.name.size());
                if (field.assetType != AssetType::None)
                {
                    const bool editable = field.inspectorMode == InspectorFieldMode::Editable &&
                        !(ImGui::GetItemFlags() & ImGuiItemFlags_Disabled);
                    if (DrawAssetValue(editor, field.assetType, current, editable))
                        commands.EnqueueSceneEdit(std::make_unique<SetComponentFieldCmd>(entity, componentType, fieldIndex, std::move(current)));
                }
                else if (field.inspectorMode != InspectorFieldMode::Editable)
                    std::visit(DrawReadOnlyValueVisitor{}, current.m_value);
                else if (auto* text = std::get_if<std::string>(&current.m_value))
                    DrawText(entity, componentType, fieldIndex, std::move(*text), commands);
                else if (field.valueType == typeid(uint32_t) || field.valueType == typeid(int32_t))
                {
                    if (field.valueType == typeid(int32_t) && component.name == "Hestia::CameraComponent" &&
                        field.name == "clearMode")
                    {
                        // ClearMode は選択肢だけを出し、実値の検査は Component の Setter に任せる
                        static constexpr const char* clearModes[] = { "Clear Color", "Sky" };
                        const int mode = static_cast<int>(std::get<int64_t>(current.m_value));
                        const int preview = mode >= 0 && mode < static_cast<int>(std::size(clearModes)) ? mode : 0;
                        if (ImGui::BeginCombo("##Value", clearModes[preview]))
                        {
                            for (int option = 0; option < static_cast<int>(std::size(clearModes)); ++option)
                            {
                                if (ImGui::Selectable(clearModes[option], option == mode))
                                    commands.EnqueueSceneEdit(std::make_unique<SetComponentFieldCmd>(entity,
                                        componentType, fieldIndex, SerializedValue{ static_cast<int64_t>(option) }));
                            }
                            ImGui::EndCombo();
                        }
                    }
                    else if (field.valueType == typeid(int32_t) &&
                        (field.name == "anchor" || field.name == "pivot"))
                    {
                        static constexpr const char* alignments[]{
                            "Top Left", "Top Center", "Top Right", "Middle Left", "Center",
                            "Middle Right", "Bottom Left", "Bottom Center", "Bottom Right"
                        };
                        int alignment = static_cast<int>(std::get<int64_t>(current.m_value));
                        if (ImGui::BeginCombo("##Value", alignments[std::clamp(alignment, 0, 8)]))
                        {
                            for (int option = 0; option < static_cast<int>(std::size(alignments)); ++option)
                            {
                                if (ImGui::Selectable(alignments[option], option == alignment))
                                    commands.EnqueueSceneEdit(std::make_unique<SetComponentFieldCmd>(entity,
                                        componentType, fieldIndex, SerializedValue{ static_cast<int64_t>(option) }));
                            }
                            ImGui::EndCombo();
                        }
                    }
                    else
                    {
                        const bool unsignedValue = field.valueType == typeid(uint32_t);
                        ImS64 value = unsignedValue ? static_cast<ImS64>(std::get<uint64_t>(current.m_value)) :
                            static_cast<ImS64>(std::get<int64_t>(current.m_value));
                        if (ImGui::InputScalar("##Value", ImGuiDataType_S64, &value))
                            commands.EnqueueSceneEdit(std::make_unique<SetComponentFieldCmd>(entity,
                                componentType, fieldIndex, SerializedValue{ static_cast<int64_t>(value) }));
                    }
                }
                else if (field.valueType == typeid(float) || field.valueType == typeid(Vector2) ||
                    field.valueType == typeid(Vector3) || field.valueType == typeid(Vector4) ||
                    field.valueType == typeid(Color) || field.valueType == typeid(Quaternion))
                    DrawNumeric(entity, componentType, fieldIndex, field, current, commands);
                else
                    std::visit(DrawReadOnlyValueVisitor{}, current.m_value);
                ImGui::PopID();
            }
            ImGui::PopID();
        }

        // 選択中の Entity の Archetype に一致する Process のうち、定義された Layout を描画する
        for (const auto process : slot->m_archetype->GetMatchingProcesses())
        {
            auto* inspector = editor.FindProcessInspector(process);
            if (!inspector || inspector->m_layout.IsEmpty())
                continue;

            ImGui::PushID(static_cast<int>(process.m_index));
            if (ImGui::CollapsingHeader(inspector->m_name.c_str(), ImGuiTreeNodeFlags_DefaultOpen))
                inspector->m_layout.DrawUI(entity, commands);
            ImGui::PopID();
        }

        if (scriptAPI)
        {
            DrawScripts(editor, entity, commands, *scriptAPI, scriptRuntime);
            if (sceneEditing)
                DrawAddActions(entity, commands, *scriptAPI, scriptRuntime);
        }
        ImGui::PopID();
        ImGui::PopID();
    }

    void InspectorWindow::DrawScripts(Editor& editor, EntityHandle entity, EditorCommandHistory& commands,
        const GameRuntimeAPI& api, void* runtime)
    {
        // 選択中の Entity だけを照会し、DLL が借用する値は変更コマンドにコピーする
        struct DrawContext
        {
            Editor& m_editor;
            EditorCommandHistory& m_commands;
            const GameRuntimeAPI& m_api;
            void* m_runtime;
        } context{ editor, commands, api, runtime };
        api.QueryAttachedScripts(runtime, &entity, 1, ScriptQueryMode::All, &context,
            [](void* context, EntityHandle entity, AssetGuid guid, std::string_view className,
                const ScriptFieldValue* fields, std::size_t count)
            {
                auto& draw = *static_cast<DrawContext*>(context);
                const auto id = AssetMetadata::FormatGuid(guid);
                const std::string label = className.empty() ? id : std::string(className);
                ImGui::PushID(id.c_str());
                if (ImGui::CollapsingHeader(label.c_str(), ImGuiTreeNodeFlags_DefaultOpen))
                {
                    for (std::size_t index = 0; index < count; ++index)
                    {
                        const auto& field = fields[index];
                        if (field.m_options.m_mode == InspectorMode::Hide)
                            continue;

                        const auto name = field.m_name;
                        ImGui::PushID(name.data(), name.data() + name.size());
                        ImGui::TextUnformatted(name.data(), name.data() + name.size());
                        if (field.m_assetType != AssetType::None || field.m_options.m_mode == InspectorMode::Editable)
                        {
                            auto value = field.m_value;
                            const bool editable = field.m_options.m_mode == InspectorMode::Editable &&
                                !(ImGui::GetItemFlags() & ImGuiItemFlags_Disabled);
                            const bool changed = field.m_assetType == AssetType::None
                                ? DrawEditableScriptField(field.m_kind, value) : DrawAssetValue(draw.m_editor, field.m_assetType, value, editable);
                            if (changed)
                            {
                                draw.m_commands.EnqueueSceneEdit(std::make_unique<SetScriptFieldCmd>(
                                    draw.m_api, draw.m_runtime, entity, guid, std::string(name), std::move(value)));
                            }
                        }
                        else
                            std::visit(DrawReadOnlyValueVisitor{}, field.m_value.m_value);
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

    void InspectorWindow::DrawText(EntityHandle entity, ComponentTypeId componentType, std::size_t fieldIndex,
        std::string current, EditorCommandHistory& commands)
    {
        // 入力中の文字列はフィールド単位で引き継ぎ、別の入力欄は現在値から始める
        const bool continuing = m_textEdit && m_textEdit->m_componentType == componentType &&
            m_textEdit->m_fieldIndex == fieldIndex;
        auto buffer = continuing ? std::move(m_textEdit->m_buffer) : std::move(current);

        // Enter で確定した値を Component の編集履歴へ送る
        if (ImGuiUtil::InputText("##Value", buffer, ImGuiInputTextFlags_EnterReturnsTrue))
        {
            commands.EnqueueSceneEdit(std::make_unique<SetComponentFieldCmd>(
                entity, componentType, fieldIndex, SerializedValue{ buffer }));
        }
        if (ImGui::IsItemActive())
        {
            m_textEdit = TextEdit{ componentType, fieldIndex, std::move(buffer) };
            m_textDrawn = true;
        }
        else if (continuing)
            m_textEdit.reset();
    }

    void InspectorWindow::DrawNumeric(EntityHandle entity, ComponentTypeId componentType,
        std::size_t fieldIndex, const SerializeFieldDescriptor& field, const SerializedValue& current,
        EditorCommandHistory& commands)
    {
        // 活性中は ImGui の操作値を使い、回転の Euler 表示を毎フレーム逆変換しない
        constexpr float degreesPerRadian = 180.0f / std::numbers::pi_v<float>;
        const bool rotation = field.valueType == typeid(Quaternion);
        const bool continuing = m_numericEdit && m_numericEdit->m_componentType == componentType &&
            m_numericEdit->m_fieldIndex == fieldIndex;
        const bool scalar = field.valueType == typeid(float);
        const bool vector2 = field.valueType == typeid(Vector2);
        const bool vector3 = field.valueType == typeid(Vector3);
        const bool color = field.valueType == typeid(Color);
        std::array<float, 4> axes{};
        if (continuing)
            axes = m_numericEdit->m_axes;
        else
        {
            if (rotation)
            {
                const auto xyz = SerializeDetail::FromSerializedValue<Quaternion>(current)->QuatToEuler() * degreesPerRadian;
                axes = { xyz.x, xyz.y, xyz.z, 0.0f };
            }
            else if (scalar)
                axes[0] = *SerializeDetail::FromSerializedValue<float>(current);
            else if (vector2)
            {
                const auto value = *SerializeDetail::FromSerializedValue<Vector2>(current);
                axes = { value.x, value.y, 0.0f, 0.0f };
            }
            else if (vector3)
            {
                const auto value = *SerializeDetail::FromSerializedValue<Vector3>(current);
                axes = { value.x, value.y, value.z, 0.0f };
            }
            else if (color)
            {
                const auto value = *SerializeDetail::FromSerializedValue<Color>(current);
                axes = { value.r, value.g, value.b, value.a };
            }
            else
            {
                const auto value = *SerializeDetail::FromSerializedValue<Vector4>(current);
                axes = { value.x, value.y, value.z, value.w };
            }
        }

        // 同じドラッグの更新を、履歴側で一つの操作としてまとめる
        bool changed = false;
        if (scalar)
            changed = ImGui::DragFloat("##Value", axes.data(), 0.01f, 0.0f, 0.0f, "%.3f");
        else if (vector2)
            changed = ImGui::DragFloat2("##Value", axes.data(), 0.1f);
        else if (vector3 || rotation)
            changed = ImGui::DragFloat3("##Value", axes.data(), 0.1f, 0.0f, 0.0f,
                rotation ? "%.2f deg" : "%.3f");
        else if (color)
            changed = ImGui::ColorEdit4("##Value", axes.data());
        else
            changed = ImGui::DragFloat4("##Value", axes.data(), 0.1f);
        const bool editing = ImGui::IsItemActive();
        const auto dragId = continuing ? m_numericEdit->m_dragId : (editing ? ++m_nextDragId : 0);
        if (changed)
        {
            SerializedValue serialized;
            if (rotation)
                serialized = SerializeDetail::ToSerializedValue(Quaternion::EulerToQuat(
                    Vector3{ axes[0], axes[1], axes[2] } / degreesPerRadian));
            else if (scalar)
                serialized = SerializeDetail::ToSerializedValue(axes[0]);
            else if (vector2)
                serialized = SerializeDetail::ToSerializedValue(Vector2{ axes[0], axes[1] });
            else if (vector3)
                serialized = SerializeDetail::ToSerializedValue(Vector3{ axes[0], axes[1], axes[2] });
            else if (color)
                serialized = SerializeDetail::ToSerializedValue(Color{ axes[0], axes[1], axes[2], axes[3] });
            else
                serialized = SerializeDetail::ToSerializedValue(Vector4{ axes[0], axes[1], axes[2], axes[3] });
            commands.EnqueueFieldEdit(std::make_unique<SetComponentFieldCmd>(
                entity, componentType, fieldIndex, std::move(serialized)), dragId);
        }
        if (editing)
        {
            m_numericEdit = NumericEdit{ componentType, fieldIndex, dragId, axes };
            m_numericDrawn = true;
        }
        else if (continuing)
            m_numericEdit.reset();
    }
}
