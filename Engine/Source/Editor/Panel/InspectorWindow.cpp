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
#include "GameCore/Include/API/GameRuntimeAPI.h"
#include "API/ScriptFieldValue.h"
#include "ECS/Component.h"
#include "ECS/ECSSystem.h"
#include "Scene/SceneSystem.h"
#include "Engine/Include/API/SerializeFields.h"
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
            void operator()(const SerializedValue::Map& fields) const
            {
                for (const auto& field : fields)
                {
                    ImGui::TextUnformatted(field.name.c_str());
                    std::visit(*this, field.value.value);
                }
            }
            void operator()(const SerializedValue::Array& items) const
            {
                if (!ImGui::TreeNode("Items", "%zu items", items.size()))
                    return;
                for (std::size_t index = 0; index < items.size(); ++index)
                {
                    ImGui::PushID(static_cast<int>(index));
                    std::visit(*this, items[index].value);
                    ImGui::PopID();
                }
                ImGui::TreePop();
            }
        };

        bool DrawAssetValue(Editor& editor, AssetType expected, SerializedValue& value, bool editable)
        {
            if (auto* guid = std::get_if<AssetGuid>(&value.value))
                return DrawAssetReference(*guid, expected, editable, true, &editor);

            // Material 配列は既存の並びを保ち、選んだスロットの値だけを変更する
            bool changed = false;
            if (auto* slots = std::get_if<SerializedValue::Array>(&value.value))
            {
                for (std::size_t i = 0; i < slots->size(); ++i)
                {
                    ImGui::PushID(static_cast<int>(i));
                    ImGui::Text("Slot %zu", i);
                    changed |= DrawAssetReference(std::get<AssetGuid>((*slots)[i].value), expected, editable, true, &editor);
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

        // Script の欄の値を型に合う InspectorUI の欄で編集する。配列は要素ごとに同じ欄を使う
        InspectorEditState DrawScriptValue(const char* name, SerializedValue& value, InspectorUI::InputTextState& text,
            InspectorItemFlags flags)
        {
            return std::visit([&](auto& item) -> InspectorEditState
            {
                using Value = std::decay_t<decltype(item)>;
                using namespace InspectorUI;
                if constexpr (std::same_as<Value, bool>)
                    return Checkbox(name, item, flags);
                else if constexpr (std::same_as<Value, std::int64_t>)
                    return DragInt64(name, item, flags);
                else if constexpr (std::same_as<Value, std::uint64_t>)
                    return DragUInt64(name, item, flags);
                else if constexpr (std::same_as<Value, double>)
                    return DragDouble(name, item, 0.01, flags);
                else if constexpr (std::same_as<Value, std::string>)
                    return InputText(name, item, text, flags);
                else if constexpr (std::same_as<Value, SerializedValue::Array>)
                    return Vector(name, item, [&](const char* label, SerializedValue& element)
                    {
                        return DrawScriptValue(label, element, text, flags);
                    });
                else
                {
                    // Asset の型を持たない参照は表示だけにする
                    BeginPropertyRow(name);
                    DrawReadOnlyValueVisitor{}(item);
                    EndPropertyRow();
                    return {};
                }
            }, value.value);
        }

        // 保存値を型へ直して編集し、変更された時だけ保存値へ戻す
        template<class T, class Draw>
        InspectorEditState EditScriptAs(SerializedValue& value, Draw draw)
        {
            auto typed = SerializeDetail::FromSerializedValue<T>(value);
            if (!typed)
                return {};
            const auto edit = draw(*typed);
            if (edit.changed)
                value = SerializeDetail::ToSerializedValue(*typed);
            return edit;
        }

        // 型の付いた Script の欄（Vector・Quaternion・Color）は Component の欄と同じウィジェットで編集する
        InspectorEditState DrawScriptField(const char* name, InspectorFieldKind kind, SerializedValue& value,
            InspectorUI::InputTextState& text, InspectorUI::DragRotationState& rotation, InspectorItemFlags flags)
        {
            using namespace InspectorUI;
            switch (kind)
            {
            case InspectorFieldKind::Quaternion:
                return EditScriptAs<Quaternion>(value, [&](Quaternion& item) { return DragRotation(name, item, rotation, 0.1f, flags); });
            case InspectorFieldKind::Vector2:
                return EditScriptAs<Vector2>(value, [&](Vector2& item) { return DragVector2(name, item, 0.1f, flags); });
            case InspectorFieldKind::Vector3:
                return EditScriptAs<Vector3>(value, [&](Vector3& item) { return DragVector3(name, item, 0.1f, flags); });
            case InspectorFieldKind::Vector4:
                return EditScriptAs<Vector4>(value, [&](Vector4& item) { return DragVector4(name, item, 0.1f, flags); });
            case InspectorFieldKind::Color:
                return EditScriptAs<Color>(value, [&](Color& item) { return ColorRGBA(name, item, flags); });
            default:
                return DrawScriptValue(name, value, text, flags);
            }
        }
    }

    InspectorWindow::InspectorWindow() : EditorWindow(EditorWindowKind::Inspector, "Inspector")
    {
        InspectorBuilder builder;
        builder.Property<&Name::value>("Name")
            .Property<&Tag::value>("Tag")
            .Property<&Layer::value>("Layer");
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
        ImGui::PushID(static_cast<int>(entity.index));
        ImGui::PushID(static_cast<int>(entity.generation));

        // Checkbox の内部ラベルは共通なので、項目ごとに ID を分ける
        ImGui::PushID("Active");
        bool active = slot->chunk->GetEntity(slot->row)->IsActive();
        if (InspectorUI::Checkbox("Active", active, InspectorItemFlags::None).changed)
            commands.EnqueueSceneEdit(std::make_unique<SetEntityActiveCmd>(entity, active));
        ImGui::PopID();

        ImGui::PushID("Static");
        bool isStatic = ECSSystem::HasComponent<StaticTag>(entity);
        if (InspectorUI::Checkbox("Static", isStatic, InspectorItemFlags::None).changed)
            commands.EnqueueSceneEdit(std::make_unique<SetEntityStaticCmd>(entity, isStatic));
        ImGui::PopID();

        // Entity の共通設定も型付き Layout で描画する
        m_commonLayout.DrawUI(entity, commands);

        // 選択中の Entity の Archetype に一致する Process のうち、定義された Layout を描画する
        for (const auto process : slot->archetype->GetMatchingProcesses())
        {
            auto* inspector = editor.FindProcessInspector(process);
            if (!inspector || inspector->layout.IsEmpty())
                continue;

            ImGui::PushID(static_cast<int>(process.index));
            const bool expanded = ImGui::CollapsingHeader(inspector->name.c_str(), ImGuiTreeNodeFlags_DefaultOpen);
            if (sceneEditing && ImGui::BeginPopupContextItem("##ProcessActions"))
            {
                // 見出しの開閉にかかわらず、現在の共有関係から削除可否を表示する
                using Status = ProcessRemoval::Status;
                const char* reason = nullptr;
                switch (ECSSystem::GetProcessRemoval(entity, process).status)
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
                inspector->layout.DrawUI(entity, commands);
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
            Editor& editor;
            EditorCommandHistory& commands;
            const GameRuntimeAPI& api;
            void* runtime;
            bool sceneEditing;
            InspectorWindow& window;
        } context{ editor, commands, api, runtime, sceneEditing, *this };
        api.QueryAttachedScripts(runtime, &entity, 1, ScriptQueryMode::All, &context,
            [](void* context, EntityHandle entity, AssetGuid guid, std::string_view className,
                const ScriptFieldValue* fields, std::size_t count)
            {
                auto& draw = *static_cast<DrawContext*>(context);
                const auto id = AssetMetadata::FormatGuid(guid);
                const std::string label = className.empty() ? id : std::string(className);
                ImGui::PushID(id.c_str());
                const bool expanded = ImGui::CollapsingHeader(label.c_str(), ImGuiTreeNodeFlags_DefaultOpen);
                if (draw.sceneEditing && ImGui::BeginPopupContextItem("##ScriptActions"))
                {
                    if (ImGui::MenuItem("Remove"))
                    {
                        draw.commands.EnqueueSceneEdit(std::make_unique<RemoveScriptCmd>(
                            draw.api, draw.runtime, entity, guid), "Remove Script");
                    }
                    ImGui::EndPopup();
                }
                if (expanded)
                {
                    for (std::size_t index = 0; index < count; ++index)
                    {
                        const auto& field = fields[index];
                        if (field.options.mode == InspectorMode::Hide)
                            continue;

                        const auto name = field.name;
                        const std::string fieldName(name);
                        ImGui::PushID(name.data(), name.data() + name.size());
                        auto value = field.value;
                        InspectorEditState edit;
                        if (field.assetType != AssetType::None)
                        {
                            // Asset の参照は種類を指定した参照欄で編集する
                            const auto row = InspectorUI::BeginPropertyRow(name);
                            ImGui::SetCursorScreenPos(row.valuePosition);
                            edit.changed = DrawAssetValue(draw.editor, field.assetType, value,
                                field.options.mode == InspectorMode::Editable && row.editable);
                            InspectorUI::EndPropertyRow();
                        }
                        else
                        {
                            // 値は Component の欄と同じ InspectorUI の欄で描き、編集できない欄は読み取り専用にする
                            const auto flags = field.options.mode == InspectorMode::Editable
                                ? InspectorItemFlags::None : InspectorItemFlags::ReadOnly;
                            edit = DrawScriptField(fieldName.c_str(), field.kind, value, draw.window.m_scriptText,
                                draw.window.m_scriptRotation, flags);
                        }

                        // 同じ欄の操作が続く間は同じ番号を使い、ドラッグ中の変更を 1 件の履歴にまとめる
                        const std::string dragKey = id + '/' + fieldName;
                        auto& window = draw.window;
                        if (edit.active && window.m_scriptDragField != dragKey)
                        {
                            window.m_scriptDragField = dragKey;
                            window.m_scriptDragId = IInspectorItem::NextDragId();
                        }
                        else if (!edit.active && window.m_scriptDragField == dragKey)
                            window.m_scriptDragField.clear();
                        if (edit.changed)
                            draw.commands.EnqueueSceneEdit(std::make_unique<SetScriptFieldCmd>(draw.api, draw.runtime,
                                entity, guid, fieldName, std::move(value)), edit.active ? window.m_scriptDragId : 0, fieldName);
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
            for (const auto& process : ECSSystem::GetProcesses())
            {
                if (!ToLowerAscii(process.name).contains(search))
                    continue;
                ImGui::PushID(static_cast<int>(process.handle.index));
                const bool selected = ImGui::Selectable(std::string(process.name).c_str());
                ImGui::PopID();
                if (selected)
                {
                    commands.EnqueueSceneEdit(std::make_unique<AddProcessCmd>(entity, process.handle), "Add Process");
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
            struct Selection { const std::string& search; AssetGuid& guid; } selection{ search, selectedScript };
            api.QueryRegisteredScripts(runtime, &selection, [](void* context, AssetGuid guid, std::string_view name)
            {
                auto& result = *static_cast<Selection*>(context);
                if (name.empty() || !ToLowerAscii(name).contains(result.search))
                    return;
                ImGui::PushID(AssetMetadata::FormatGuid(guid).c_str());
                if (ImGui::Selectable(std::string(name).c_str()))
                    result.guid = guid;
                ImGui::PopID();
            });
            return static_cast<bool>(selectedScript);
        });
        if (selectedScript)
            commands.EnqueueSceneEdit(std::make_unique<AddScriptCmd>(api, runtime, entity, selectedScript), "Add Script");
    }
}
