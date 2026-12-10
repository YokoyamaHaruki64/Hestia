/*=============================================================================

 File   : HierarchyWindow.cpp
 Desc   : 現在の Scene にある Entity の親子関係を表示する

------------------------------------------------------------------------------

 Date   : 2026/12/06
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Editor/Panel/HierarchyWindow.h"

#include <algorithm>
#include <cfloat>
#include <cstring>
#include <memory>
#include <utility>
#include "Editor/Command/EditorCommandHistory.h"
#include "Editor/Command/EntityHierarchyCommands.h"
#include "Editor/Command/EntityEditCommands.h"
#include "Editor/Editor.h"
#include "Editor/ImGuiUtil.h"
#include "Editor/Panel/AssetReferenceField.h"
#include "ECS/Component.h"
#include "ECS/ECSSystem.h"
#include "Scene/SceneSystem.h"
#include "Transform/EntityHierarchy.h"
#include "UI/UIData.h"
#include "imgui_internal.h"

namespace Hestia
{
    namespace
    {
        constexpr char ENTITY_PAYLOAD_TYPE[] = "HestiaHierarchyEntity";
    }

    void HierarchyWindow::OnStateChanged(EditorWindowState state)
    {
        if (state == EditorWindowState::None)
            ResetSelection();
    }

    void HierarchyWindow::ResetSelection() noexcept
    {
        m_selected = {};
        m_rename.reset();
    }

    void HierarchyWindow::Reset()
    {
        ResetSelection();
        m_expanded.clear();
        m_roots.clear();
        m_rows.clear();
    }

    void HierarchyWindow::SelectCreated(EntityHandle entity)
    {
        m_selected = entity;
        m_rename.reset();
        for (auto parent = EntityHierarchy::GetParent(entity); parent.IsValid(); parent = EntityHierarchy::GetParent(parent))
            m_expanded.insert(parent);
    }

    void HierarchyWindow::Draw(Editor& editor, EditorCommandHistory& commands, bool editing, bool sceneEditing)
    {
        if (m_selected.IsValid() && !ECSSystem::GetLiveEntitySlot(m_selected))
            ResetSelection();
        if (!sceneEditing)
            m_rename.reset();
        m_renameDrawn = false;

        const auto position = ImGui::GetMainViewport()->WorkPos;
        ImGui::SetNextWindowPos({ position.x + 24.0f, position.y + 370.0f }, ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize({ 280.0f, 420.0f }, ImGuiCond_FirstUseEver);
        if (Begin())
        {
            ImGui::BeginDisabled(!editing);

            // スクロール範囲の外にルートのドロップ先を表示する
            const auto scene = SceneSystem::GetCurrentSceneName();
            if (scene.empty())
                ImGui::TextUnformatted("Scene Root");
            else
                ImGui::Text("Scene Root (%.*s)", static_cast<int>(scene.size()), scene.data());
            if (editing)
                AcceptDrop({}, commands, sceneEditing);
            if (sceneEditing)
                DrawRootMenu(editor, "##RootActions");

            if (ImGui::BeginChild("EntityTree"))
            {
                // 開いている枝を行に並べ、スクロール範囲に合わせて ImGui に渡す
                CollectRows();
                ImGuiListClipper clipper;
                clipper.Begin(static_cast<int>(m_rows.size()));

                // ドラッグ元が画面外へスクロールしてもプレビューを維持する
                const auto* payload = ImGui::GetDragDropPayload();
                if (payload && payload->IsDataType(ENTITY_PAYLOAD_TYPE) && payload->DataSize == sizeof(EntityHandle))
                {
                    EntityHandle source;
                    std::memcpy(&source, payload->Data, sizeof(source));
                    const auto row = std::ranges::find(m_rows, source, &Row::m_entity);
                    if (row != m_rows.end())
                        clipper.IncludeItemByIndex(static_cast<int>(row - m_rows.begin()));
                }
                while (clipper.Step())
                {
                    for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; ++index)
                        DrawRow(editor, m_rows[index], commands, sceneEditing);
                }

                // 行の下に残った余白は選択解除と Scene ルートへの Prefab ドロップに使う
                const auto remaining = ImGui::GetContentRegionAvail();
                if (remaining.x > 0.0f && remaining.y > 0.0f)
                {
                    ImGui::InvisibleButton("##TreeSpace", remaining);
                    if (ImGui::IsItemClicked())
                        ResetSelection();
                    if (sceneEditing && ImGui::BeginDragDropTarget())
                    {
                        if (const auto prefab = AcceptAssetDrop(AssetType::Prefab))
                            commands.EnqueueSceneEdit(std::make_unique<InstantiatePrefabCmd>(prefab, EntityHandle{}, commands),
                                "Instantiate Prefab");
                        ImGui::EndDragDropTarget();
                    }
                    if (sceneEditing)
                        DrawRootMenu(editor, "##SpaceActions");
                }
            }
            ImGui::EndChild();
            ImGui::EndDisabled();
        }
        ImGui::End();

        if (m_rename && !m_rename->m_focus && !m_renameDrawn)
            m_rename.reset();
    }

    void HierarchyWindow::CollectRows()
    {
        m_roots.clear();
        m_rows.clear();

        // ルートは Handle 順、子は Transform の登録順を使う
        EntityHierarchy::CollectRoots(m_roots);
        std::ranges::sort(m_roots, {}, &EntityHandle::m_index);
        for (const auto root : m_roots)
            AppendRows(root, 0);
    }

    void HierarchyWindow::AppendRows(EntityHandle handle, int depth)
    {
        const auto* entity = ECSSystem::GetEntity(handle);
        if (entity == nullptr || entity->IsDestroy())
            return;

        m_rows.push_back({ handle, depth });
        if (m_expanded.contains(handle))
        {
            for (const auto child : EntityHierarchy::GetChildren(handle))
                AppendRows(child, depth + 1);
        }
    }

    void HierarchyWindow::DrawRow(Editor& editor, const Row& row, EditorCommandHistory& commands, bool sceneEditing)
    {
        const auto handle = row.m_entity;
        const auto& entity = *ECSSystem::GetEntity(handle);

        // クリップ範囲を行番号で求められるよう、名前は一行に収める
        const std::string_view fullName = ECSSystem::GetComponent<const Name>(handle)->m_value;
        auto name = fullName.substr(0, fullName.find_first_of("\r\n"));
        if (name.empty())
            name = "(Unnamed)";

        auto flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth |
            ImGuiTreeNodeFlags_NoTreePushOnOpen;
        if (EntityHierarchy::GetChildren(handle).empty())
            flags |= ImGuiTreeNodeFlags_Leaf;
        const bool selected = handle == m_selected && GetState() != EditorWindowState::None;
        const bool semiSelected = selected && GetState() == EditorWindowState::SemiSelect;
        if (selected)
            flags |= ImGuiTreeNodeFlags_Selected;
        const float indent = row.m_depth * ImGui::GetStyle().IndentSpacing;
        if (row.m_depth > 0)
            ImGui::Indent(indent);
        ImGui::PushID(static_cast<int>(handle.m_index));
        ImGui::PushID(static_cast<int>(handle.m_generation));
        if (m_rename && m_rename->m_entity == handle)
        {
            DrawRename(commands);
            ImGui::PopID();
            ImGui::PopID();
            if (row.m_depth > 0)
                ImGui::Unindent(indent);
            return;
        }
        const bool inactive = !entity.IsActive();
        if (inactive)
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        if (semiSelected)
            ImGui::PushStyleColor(ImGuiCol_Header, ImGui::GetColorU32(ImGuiCol_Header, 0.45f));
        ImGui::SetNextItemOpen(m_expanded.contains(handle), ImGuiCond_Always);
        const bool open = ImGui::TreeNodeEx("Entity", flags, "%.*s", static_cast<int>(name.size()), name.data());
        if (semiSelected)
            ImGui::PopStyleColor();
        if (inactive)
            ImGui::PopStyleColor();
        // 開閉は Handle に記録し、次のフレームで行リストに反映する
        if (ImGui::IsItemToggledOpen())
        {
            if (open)
                m_expanded.insert(handle);
            else
                m_expanded.erase(handle);
        }
        else if (ImGui::IsItemClicked())
        {
            m_selected = handle;
            m_rename.reset();
        }

        // ツリーの走査が終わるまで World を変更せず、Handle だけを渡す
        if (!(ImGui::GetItemFlags() & ImGuiItemFlags_Disabled))
            AcceptDrop(handle, commands, sceneEditing);
        if (ImGui::BeginDragDropSource())
        {
            ImGui::SetDragDropPayload(ENTITY_PAYLOAD_TYPE, &handle, sizeof(handle));
            ImGui::TextUnformatted(name.data(), name.data() + name.size());
            ImGui::EndDragDropSource();
        }
        if (sceneEditing && ImGui::BeginPopupContextItem("##EntityActions"))
        {
            if (m_selected != handle)
                m_rename.reset();
            m_selected = handle;
            if (ImGui::MenuItem("Create Empty Child"))
                editor.CreateHierarchyEntity(handle, EditorEntityKind::Empty);
            const bool canParentUI = ECSSystem::GetComponent<const Canvas>(handle) != nullptr ||
                ECSSystem::GetComponent<const UITransform>(handle) != nullptr;
            if (canParentUI)
            {
                if (ImGui::BeginMenu("Create UI Child"))
                {
                    if (ImGui::MenuItem("UI Element"))
                        editor.CreateHierarchyEntity(handle, EditorEntityKind::UI);
                    if (ImGui::MenuItem("Image"))
                        editor.CreateHierarchyEntity(handle, EditorEntityKind::UIImage);
                    ImGui::EndMenu();
                }
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Rename"))
                m_rename = RenameEdit{ handle, std::string(fullName) };
            if (ImGui::MenuItem("Duplicate"))
                editor.DuplicateHierarchy(handle);
            if (ImGui::MenuItem("Copy"))
                editor.CopyHierarchy(handle);
            if (ImGui::MenuItem("Paste", nullptr, false, !editor.m_hierarchyClipboard.empty()))
                editor.PasteHierarchy(handle);
            if (!ECSSystem::GetComponent<const Canvas>(handle) &&
                EntityHierarchy::GetParent(handle).IsValid() && ImGui::MenuItem("Move to Root"))
                commands.EnqueueSceneEdit(std::make_unique<ReparentEntityCmd>(handle, EntityHandle{}), "Move to Root");
            ImGui::Separator();
            if (ImGui::MenuItem("Delete"))
                editor.DeleteHierarchy(handle);
            ImGui::EndPopup();
        }

        ImGui::PopID();
        ImGui::PopID();
        if (row.m_depth > 0)
            ImGui::Unindent(indent);
    }

    void HierarchyWindow::DrawRootMenu(Editor& editor, const char* popupId)
    {
        if (!ImGui::BeginPopupContextItem(popupId))
            return;

        if (ImGui::MenuItem("Create Empty"))
            editor.CreateHierarchyEntity({}, EditorEntityKind::Empty);
        if (ImGui::MenuItem("Create Canvas"))
            editor.CreateHierarchyEntity({}, EditorEntityKind::Canvas);
        if (ImGui::MenuItem("Create Directional Light"))
            editor.CreateHierarchyEntity({}, EditorEntityKind::DirectionalLight);
        if (ImGui::MenuItem("Paste", nullptr, false, !editor.m_hierarchyClipboard.empty()))
            editor.PasteHierarchy({});
        ImGui::EndPopup();
    }

    void HierarchyWindow::DrawRename(EditorCommandHistory& commands)
    {
        // 行高を維持して、クリッパーのスクロール計算と名前欄の位置を揃える
        m_renameDrawn = true;
        auto& edit = *m_rename;
        const float labelStart = ImGui::GetTreeNodeToLabelSpacing();
        ImGui::Indent(labelStart);
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2{ ImGui::GetStyle().FramePadding.x, 0.0f });
        if (std::exchange(edit.m_focus, false))
            ImGui::SetKeyboardFocusHere();
        const bool entered = ImGuiUtil::InputText("##Name", edit.m_name,
            ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
        ImGui::PopStyleVar();
        ImGui::Unindent(labelStart);

        // Inspector と同じ Name フィールドの変更を履歴へ送る
        if (entered)
        {
            const auto nameType = *ECSSystem::GetRegistry()->GetId<Name>();
            commands.EnqueueSceneEdit(std::make_unique<SetComponentFieldCmd>(edit.m_entity, nameType, 0,
                SerializedValue{ std::move(edit.m_name) }), "Rename Entity");
            m_rename.reset();
        }
        else if (ImGui::IsItemDeactivated())
            m_rename.reset();
    }

    void HierarchyWindow::AcceptDrop(EntityHandle parent, EditorCommandHistory& commands, bool sceneEditing)
    {
        if (!ImGui::BeginDragDropTarget())
            return;

        // ImGui が保持するバイト列から Handle を取り出し、ドロップを予約する
        const auto* payload = ImGui::AcceptDragDropPayload(ENTITY_PAYLOAD_TYPE);
        if (payload != nullptr && payload->DataSize == sizeof(EntityHandle))
        {
            EntityHandle child;
            std::memcpy(&child, payload->Data, sizeof(child));
            commands.EnqueueSceneEdit(std::make_unique<ReparentEntityCmd>(child, parent), "Change Parent");
        }
        if (sceneEditing)
        {
            if (const auto prefab = AcceptAssetDrop(AssetType::Prefab))
                commands.EnqueueSceneEdit(std::make_unique<InstantiatePrefabCmd>(prefab, parent, commands), "Instantiate Prefab");
        }
        ImGui::EndDragDropTarget();
    }
}
