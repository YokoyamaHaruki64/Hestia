/*=============================================================================

 File   : EditorWindows.cpp
 Desc   : ゲーム映像、Hierarchy のツリー、Inspector を ImGui で描画する。

------------------------------------------------------------------------------

 Date   : 2026/11/30
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Editor/EditorWindows.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <numbers>
#include <type_traits>
#include <utility>

#include "imgui.h"
#include "Asset/AssetMetadata.h"
#include "ECS/Component.h"
#include "ECS/ECSSystem.h"
#include "Scene/SceneSystem.h"
#include "Transform/TransformData.h"

namespace Hestia
{
    void GameWindow::Draw(std::uint64_t textureId)
    {
        m_viewportId = 0;
        if (ImGui::Begin("Game", nullptr, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
        {
            // Win32 の内容領域から 16:9 の整数ピクセル寸法を求める
            const auto available = ImGui::GetContentRegionAvail();
            const float units = std::floor(std::min(available.x / 16.0f, available.y / 9.0f));
            if (units >= 1.0f)
            {
                m_screenSize = { units * 16.0f, units * 9.0f };
                m_viewportId = ImGui::GetWindowViewport()->ID;

                // 表示を再開したフレームは、次フレームの Scene 描画に向けてサイズだけ反映する
                if (textureId)
                {
                    const auto cursor = ImGui::GetCursorPos();
                    ImGui::SetCursorPos({ cursor.x + (available.x - m_screenSize.x) * 0.5f,
                        cursor.y + (available.y - m_screenSize.y) * 0.5f });
                    ImGui::Image(static_cast<ImTextureID>(textureId), { m_screenSize.x, m_screenSize.y });
                }
            }
        }
        ImGui::End();
    }

    namespace
    {
        constexpr char ENTITY_PAYLOAD_TYPE[] = "HestiaHierarchyEntity";

        void DrawHistoryShortcuts(EditorCommandHistory& commands)
        {
            // テキスト編集の Undo は ImGui の入力欄に任せる
            if (ImGui::GetIO().WantTextInput)
                return;
            if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Z))
                commands.RequestUndo();
            if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Y) ||
                ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z))
                commands.RequestRedo();
        }

        void DrawReadOnlyValue(const SerializedValue& value)
        {
            std::visit([](const auto& item)
            {
                using Value = std::decay_t<decltype(item)>;
                if constexpr (std::is_same_v<Value, bool>)
                    ImGui::TextUnformatted(item ? "true" : "false");
                else if constexpr (std::is_same_v<Value, int64_t>)
                    ImGui::Text("%lld", static_cast<long long>(item));
                else if constexpr (std::is_same_v<Value, uint64_t>)
                    ImGui::Text("%llu", static_cast<unsigned long long>(item));
                else if constexpr (std::is_same_v<Value, double>)
                    ImGui::Text("%.6g", item);
                else if constexpr (std::is_same_v<Value, std::string>)
                    ImGui::TextUnformatted(item.data(), item.data() + item.size());
                else if constexpr (std::is_same_v<Value, AssetRef>)
                    ImGui::Text("%s:%u", AssetMetadata::FormatGuid(item.m_guid).c_str(), item.m_localId);
                else if constexpr (std::is_same_v<Value, SerializedValue::Array>)
                {
                    if (ImGui::TreeNode("Items", "%zu items", item.size()))
                    {
                        for (std::size_t index = 0; index < item.size(); ++index)
                        {
                            ImGui::PushID(static_cast<int>(index));
                            DrawReadOnlyValue(item[index]);
                            ImGui::PopID();
                        }
                        ImGui::TreePop();
                    }
                }
            }, value.m_value);
        }
    }

    void HierarchyWindow::Draw(EntityHandle& selected, EditorCommandHistory& commands)
    {
        const auto position = ImGui::GetMainViewport()->WorkPos;
        ImGui::SetNextWindowPos({ position.x + 24.0f, position.y + 370.0f }, ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize({ 280.0f, 420.0f }, ImGuiCond_FirstUseEver);
        if (ImGui::Begin("Hierarchy"))
        {
            DrawHistoryShortcuts(commands);
            // スクロール範囲の外にルートのドロップ先を表示する
            const auto scene = SceneSystem::GetCurrentSceneName();
            if (scene.empty())
                ImGui::TextUnformatted("Scene Root");
            else
                ImGui::Text("Scene Root (%.*s)", static_cast<int>(scene.size()), scene.data());
            AcceptParentDrop({}, commands);

            // 現フレームのルートだけを収集し、展開された子を描画時に辿る
            m_roots.clear();
            if (const auto* registry = ECSSystem::GetRegistry())
            {
                const std::array required{ *registry->GetId<TransformHierarchy>() };
                for (const auto* archetype : ECSSystem::QueryArchetypes(required))
                {
                    const auto column = archetype->FindColumn(required.front());
                    for (std::size_t i = 0; i < archetype->GetChunkCount(); ++i)
                    {
                        const auto& chunk = archetype->GetChunk(i);
                        const auto rows = chunk.GetEntities();
                        for (std::size_t row = 0; row < rows.size(); ++row)
                        {
                            const auto* hierarchy = static_cast<const TransformHierarchy*>(chunk.GetElement(column, row));
                            if (!rows[row].IsDestroy() && !hierarchy->m_parent.IsValid())
                                m_roots.push_back(rows[row].GetHandle());
                        }
                    }
                }
                std::ranges::sort(m_roots, {}, &EntityHandle::m_index);
            }

            // 子ウィンドウの空白だけを選択解除に使う
            if (ImGui::BeginChild("EntityTree"))
            {
                DrawHistoryShortcuts(commands);
                for (const auto root : m_roots)
                    DrawNode(root, selected, commands);
                if (ImGui::IsWindowHovered() && !ImGui::IsAnyItemHovered() &&
                    ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                    selected = {};
            }
            ImGui::EndChild();
        }
        ImGui::End();
    }

    void HierarchyWindow::DrawNode(EntityHandle handle, EntityHandle& selected, EditorCommandHistory& commands)
    {
        const auto* entity = ECSSystem::GetEntity(handle);
        if (entity == nullptr || entity->IsDestroy())
            return;

        // 表示名が変わっても同じ Handle の選択と開閉を保持する
        const auto& hierarchy = *ECSSystem::GetComponent<const TransformHierarchy>(handle);
        const auto& name = ECSSystem::GetComponent<const Name>(handle)->m_value;
        auto flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth;
        if (hierarchy.m_children.empty())
            flags |= ImGuiTreeNodeFlags_Leaf;
        if (handle == selected)
            flags |= ImGuiTreeNodeFlags_Selected;
        ImGui::PushID(static_cast<int>(handle.m_index));
        ImGui::PushID(static_cast<int>(handle.m_generation));
        const bool inactive = !entity->IsActive();
        if (inactive)
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        const bool open = ImGui::TreeNodeEx("Entity", flags, "%s", name.empty() ? "(Unnamed)" : name.c_str());
        if (inactive)
            ImGui::PopStyleColor();
        if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
            selected = handle;

        // ツリーの走査が終わるまで World を変更せず、Handle だけを渡す
        AcceptParentDrop(handle, commands);
        if (ImGui::BeginDragDropSource())
        {
            ImGui::SetDragDropPayload(ENTITY_PAYLOAD_TYPE, &handle, sizeof(handle));
            ImGui::TextUnformatted(name.empty() ? "(Unnamed)" : name.c_str());
            ImGui::EndDragDropSource();
        }
        if (hierarchy.m_parent.IsValid() && ImGui::BeginPopupContextItem("##EntityActions"))
        {
            if (ImGui::MenuItem("Move to Root"))
                commands.Enqueue(std::make_unique<ReparentEntityCmd>(handle, EntityHandle{}), "Move to Root");
            ImGui::EndPopup();
        }

        if (open)
        {
            for (const auto child : hierarchy.m_children)
                DrawNode(child, selected, commands);
            ImGui::TreePop();
        }
        ImGui::PopID();
        ImGui::PopID();
    }

    void HierarchyWindow::AcceptParentDrop(EntityHandle parent, EditorCommandHistory& commands)
    {
        if (!ImGui::BeginDragDropTarget())
            return;

        // ImGui が保持するバイト列から Handle を取り出し、ドロップを予約する
        const auto* payload = ImGui::AcceptDragDropPayload(ENTITY_PAYLOAD_TYPE);
        if (payload != nullptr && payload->DataSize == sizeof(EntityHandle))
        {
            EntityHandle child;
            std::memcpy(&child, payload->Data, sizeof(child));
            commands.Enqueue(std::make_unique<ReparentEntityCmd>(child, parent), "Change Parent");
        }
        ImGui::EndDragDropTarget();
    }

    void InspectorWindow::Draw(EntityHandle entity, EditorCommandHistory& commands)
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
        if (ImGui::Begin("Inspector"))
        {
            DrawHistoryShortcuts(commands);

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
                DrawEntity(entity, commands);
            else
                ImGui::TextDisabled("No Entity selected");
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
    }

    void InspectorWindow::DrawEntity(EntityHandle entity, EditorCommandHistory& commands)
    {
        const auto* slot = ECSSystem::GetLiveEntitySlot(entity);
        if (slot == nullptr)
            return;

        // 選択を変えたフレームに別 Entity の入力欄へ編集状態を持ち越さない
        ImGui::PushID(static_cast<int>(entity.m_index));
        ImGui::PushID(static_cast<int>(entity.m_generation));
        bool active = slot->m_chunk->GetEntity(slot->m_row)->IsActive();
        if (ImGui::Checkbox("Active", &active))
            commands.Enqueue(std::make_unique<SetEntityActiveCmd>(entity, active));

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
                if (field.inspectorMode != InspectorFieldMode::Editable)
                    DrawReadOnlyValue(current);
                else if (auto* text = std::get_if<std::string>(&current.m_value))
                    DrawText(entity, componentType, fieldIndex, std::move(*text), commands);
                else if (field.valueType == typeid(uint32_t))
                {
                    // 負数や uint32_t の範囲外は、登録済みフィールドの型変換で拒否する
                    ImS64 value = static_cast<ImS64>(std::get<uint64_t>(current.m_value));
                    if (ImGui::InputScalar("##Value", ImGuiDataType_S64, &value))
                    {
                        commands.Enqueue(std::make_unique<SetComponentFieldCmd>(
                            entity, componentType, fieldIndex, SerializedValue{ static_cast<int64_t>(value) }));
                    }
                }
                else if (field.valueType == typeid(Vector3) || field.valueType == typeid(Quaternion))
                    DrawNumeric(entity, componentType, fieldIndex, field, current, commands);
                else
                    DrawReadOnlyValue(current);
                ImGui::PopID();
            }
            ImGui::PopID();
        }
        ImGui::PopID();
        ImGui::PopID();
    }

    void InspectorWindow::DrawText(EntityHandle entity, ComponentTypeId componentType, std::size_t fieldIndex,
        std::string current, EditorCommandHistory& commands)
    {
        // 入力中の文字列はフィールド単位で引き継ぎ、別の入力欄は現在値から始める
        const bool continuing = m_textEdit && m_textEdit->m_componentType == componentType &&
            m_textEdit->m_fieldIndex == fieldIndex;
        auto buffer = continuing ? std::move(m_textEdit->m_buffer) : std::move(current);

        // ImGui から増量を求められた時点で String の入力バッファを伸ばす
        const auto resize = [](ImGuiInputTextCallbackData* data)
        {
            auto& text = *static_cast<std::string*>(data->UserData);
            text.resize(data->BufTextLen);
            data->Buf = text.data();
            return 0;
        };
        if (ImGui::InputText("##Value", buffer.data(), buffer.capacity() + 1,
            ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackResize, resize, &buffer))
        {
            commands.Enqueue(std::make_unique<SetComponentFieldCmd>(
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
        std::array<float, 3> axes;
        if (continuing)
            axes = m_numericEdit->m_axes;
        else
        {
            const auto xyz = rotation ?
                SerializeDetail::FromSerializedValue<Quaternion>(current)->QuatToEuler() * degreesPerRadian :
                *SerializeDetail::FromSerializedValue<Vector3>(current);
            axes = { xyz.x, xyz.y, xyz.z };
        }

        // 同じドラッグの更新を、履歴側で一つの操作としてまとめる
        const bool changed = ImGui::DragFloat3("##Value", axes.data(), 0.1f, 0.0f, 0.0f,
            rotation ? "%.2f deg" : "%.3f");
        const bool editing = ImGui::IsItemActive();
        const auto dragId = continuing ? m_numericEdit->m_dragId : (editing ? ++m_nextDragId : 0);
        if (changed)
        {
            const Vector3 value{ axes[0], axes[1], axes[2] };
            auto serialized = rotation ?
                SerializeDetail::ToSerializedValue(Quaternion::EulerToQuat(value / degreesPerRadian)) :
                SerializeDetail::ToSerializedValue(value);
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
