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
#include "imgui_internal.h"
#include "Asset/AssetMetadata.h"
#include "Asset/AssetSystem.h"
#include "Editor/AssetBrowser.h"
#include "Editor/Editor.h"
#include "Engine/Include/API/ScriptFieldValue.h"
#include "ECS/Component.h"
#include "ECS/ECSSystem.h"
#include "Scene/SceneSystem.h"
#include "Transform/TransformData.h"
#include "Utility/Include/StringUtils.h"

namespace Hestia
{
    namespace
    {
        // 呼び出し元で現在の ImGui アイテムをドロップ先にしてから、受け付ける型を照合する
        AssetGuid AcceptAssetDrop(AssetType expected)
        {
            const auto* database = AssetSystem::GetActiveDatabase();
            const auto* payload = ImGui::GetDragDropPayload();
            if (!database || !payload || !payload->IsDataType(AssetBrowser::ASSET_PAYLOAD) ||
                payload->DataSize != sizeof(AssetGuid))
                return {};

            AssetGuid dropped;
            std::memcpy(&dropped, payload->Data, sizeof(dropped));
            const auto* asset = database->FindByGuid(dropped);
            return asset && asset->m_type == expected && ImGui::AcceptDragDropPayload(AssetBrowser::ASSET_PAYLOAD) ?
                dropped : AssetGuid{};
        }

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
    }

    bool EditorWindow::Begin(ImGuiWindowFlags flags)
    {
        const bool visible = ImGui::Begin(m_title, nullptr, flags);
        m_window = ImGui::GetCurrentWindowRead();
        return visible;
    }

    bool EditorWindow::HasFocus() const
    {
        // 子ウィンドウとコンテキストメニューの入力も、元のパネルに帰属する
        auto* focused = ImGui::GetCurrentContext()->NavWindow;
        return m_window && m_window->Active && focused && ImGui::IsWindowChildOf(focused, m_window, true, false);
    }

    void EditorWindow::SetState(EditorWindowState state)
    {
        if (m_state == state)
            return;
        m_state = state;
        OnStateChanged(state);
    }

    void GameWindow::Draw(std::uint64_t textureId)
    {
        m_viewportId = 0;
        if (Begin(ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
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

    void SceneWindow::Draw(std::uint64_t textureId)
    {
        m_request.reset();
        if (Begin(ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
        {
            // Scene は内容領域のアスペクト比をそのまま使う
            const auto available = ImGui::GetContentRegionAvail();
            const auto maxSize = static_cast<float>(D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION);
            const Vector2 size{ std::floor(std::min(available.x, maxSize)),
                std::floor(std::min(available.y, maxSize)) };
            if (size.x >= 1.0f && size.y >= 1.0f)
            {
                // 映像が得られる前も、画像と同じ領域でカメラ入力を受け付ける
                const auto origin = ImGui::GetCursorScreenPos();
                UpdateCamera(ImGui::IsWindowHovered() &&
                    ImGui::IsMouseHoveringRect(origin, { origin.x + size.x, origin.y + size.y }));

                const auto view = Matrix4x4_SIMD::LookToLH(Vector3_SIMD::Load(m_position),
                    Vector3_SIMD::Load(m_rotation.Forward()), Vector3_SIMD::Load(m_rotation.Up()));
                const auto projection = Matrix4x4_SIMD::PerspectiveFovLH(0.8f, size.x / size.y, 0.2f, 1600.0f);
                m_request = SceneViewRequest{ size, ImGui::GetWindowViewport()->ID, { view, projection, m_position } };
                if (textureId)
                    ImGui::Image(static_cast<ImTextureID>(textureId), { size.x, size.y });
            }
        }
        if (!m_request)
            m_dragButton = -1;
        ImGui::End();
    }

    void SceneWindow::UpdateCamera(bool hovered)
    {
        constexpr float rotationSensitivity = 0.003f;
        constexpr float panSensitivity = 0.5f;
        constexpr float dollySensitivity = 2.0f;
        constexpr float wheelDistance = 50.0f;
        constexpr float moveSpeed = 100.0f;
        constexpr float fastMoveMultiplier = 10.0f;
        constexpr float pitchLimit = 89.0f * std::numbers::pi_v<float> / 180.0f;

        // ホイールは画像領域の上で、ボタンを押さずに前後移動できる
        const auto& io = ImGui::GetIO();
        if (hovered && io.MouseWheel != 0.0f)
            m_position += m_rotation.Forward() * (io.MouseWheel * wheelDistance);

        // 画像内で押したボタンを保持し、範囲外でも解放かフォーカス喪失まで追う
        if (m_dragButton != -1 && (!ImGui::IsMouseDown(m_dragButton) || !ImGui::IsWindowFocused()))
            m_dragButton = -1;
        if (m_dragButton == -1)
        {
            if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right))
                m_dragButton = ImGuiMouseButton_Right;
            else if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Middle))
                m_dragButton = ImGuiMouseButton_Middle;
            if (m_dragButton != -1)
                ImGui::SetWindowFocus();
            return;
        }

        // 中ドラッグと Alt＋右ドラッグは、カメラのローカル軸に沿って移動する
        if (m_dragButton == ImGuiMouseButton_Middle)
        {
            m_position += (m_rotation.Up() * io.MouseDelta.y - m_rotation.Right() * io.MouseDelta.x) * panSensitivity;
            return;
        }
        if (io.KeyAlt)
        {
            m_position -= m_rotation.Forward() * (io.MouseDelta.y * dollySensitivity);
            return;
        }

        // World の上軸で水平回転し、カメラの右軸で上下を向く
        if (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f)
        {
            const auto yaw = Quaternion::FromAxisAngle(Vector3::Up(), io.MouseDelta.x * rotationSensitivity);
            const auto orientation = m_rotation * yaw;
            const float pitch = std::asin(std::clamp(orientation.Forward().y, -1.0f, 1.0f));
            const float nextPitch = std::clamp(pitch - io.MouseDelta.y * rotationSensitivity, -pitchLimit, pitchLimit);
            m_rotation = (orientation * Quaternion::FromAxisAngle(orientation.Right(), pitch - nextPitch)).Normalized();
        }

        // 斜めの入力も同じ速度に揃え、Editor の実経過時間で移動する
        const float forward = static_cast<float>(ImGui::IsKeyDown(ImGuiKey_W) - ImGui::IsKeyDown(ImGuiKey_S));
        const float right = static_cast<float>(ImGui::IsKeyDown(ImGuiKey_D) - ImGui::IsKeyDown(ImGuiKey_A));
        if (forward != 0.0f || right != 0.0f)
        {
            const auto direction = m_rotation.Forward() * forward + m_rotation.Right() * right;
            const float speed = io.KeyShift ? moveSpeed * fastMoveMultiplier : moveSpeed;
            m_position += direction.Normalized() * (speed * io.DeltaTime);
        }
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

    namespace
    {
        constexpr char ENTITY_PAYLOAD_TYPE[] = "HestiaHierarchyEntity";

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

        int ResizeText(ImGuiInputTextCallbackData* data)
        {
            auto& text = *static_cast<std::string*>(data->UserData);
            text.resize(data->BufTextLen);
            data->Buf = text.data();
            return 0;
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
                return ImGui::InputText("##Value", item.data(), item.capacity() + 1,
                    INPUT_FLAGS | ImGuiInputTextFlags_CallbackResize, ResizeText, &item);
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

    void HierarchyWindow::OnStateChanged(EditorWindowState state)
    {
        if (state == EditorWindowState::None)
            ResetSelection();
    }

    void HierarchyWindow::Reset()
    {
        ResetSelection();
        m_expanded.clear();
        m_roots.clear();
        m_rows.clear();
    }

    void HierarchyWindow::Draw(EditorCommandHistory& commands, bool editing, bool sceneEditing)
    {
        if (m_selected.IsValid() && !ECSSystem::GetLiveEntitySlot(m_selected))
            ResetSelection();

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
                        DrawRow(m_rows[index], commands, sceneEditing);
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
                }
            }
            ImGui::EndChild();
            ImGui::EndDisabled();
        }
        ImGui::End();
    }

    void HierarchyWindow::CollectRows()
    {
        m_roots.clear();
        m_rows.clear();
        const auto* registry = ECSSystem::GetRegistry();
        if (!registry)
            return;

        // ルートは Handle 順、子は TransformHierarchy の登録順を使う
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
            for (const auto child : ECSSystem::GetComponent<const TransformHierarchy>(handle)->m_children)
                AppendRows(child, depth + 1);
        }
    }

    void HierarchyWindow::DrawRow(const Row& row, EditorCommandHistory& commands, bool sceneEditing)
    {
        const auto handle = row.m_entity;
        const auto& entity = *ECSSystem::GetEntity(handle);
        const auto& hierarchy = *ECSSystem::GetComponent<const TransformHierarchy>(handle);

        // クリップ範囲を行番号で求められるよう、名前は一行に収める
        const std::string_view fullName = ECSSystem::GetComponent<const Name>(handle)->m_value;
        auto name = fullName.substr(0, fullName.find_first_of("\r\n"));
        if (name.empty())
            name = "(Unnamed)";

        auto flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth |
            ImGuiTreeNodeFlags_NoTreePushOnOpen;
        if (hierarchy.m_children.empty())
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
            m_selected = handle;

        // ツリーの走査が終わるまで World を変更せず、Handle だけを渡す
        if (!(ImGui::GetItemFlags() & ImGuiItemFlags_Disabled))
            AcceptDrop(handle, commands, sceneEditing);
        if (ImGui::BeginDragDropSource())
        {
            ImGui::SetDragDropPayload(ENTITY_PAYLOAD_TYPE, &handle, sizeof(handle));
            ImGui::TextUnformatted(name.data(), name.data() + name.size());
            ImGui::EndDragDropSource();
        }
        if (hierarchy.m_parent.IsValid() && ImGui::BeginPopupContextItem("##EntityActions"))
        {
            if (ImGui::MenuItem("Move to Root"))
                commands.EnqueueSceneEdit(std::make_unique<ReparentEntityCmd>(handle, EntityHandle{}), "Move to Root");
            ImGui::EndPopup();
        }

        ImGui::PopID();
        ImGui::PopID();
        if (row.m_depth > 0)
            ImGui::Unindent(indent);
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
                else if (field.valueType == typeid(uint32_t))
                {
                    // 負数や uint32_t の範囲外は、登録済みフィールドの型変換で拒否する
                    ImS64 value = static_cast<ImS64>(std::get<uint64_t>(current.m_value));
                    if (ImGui::InputScalar("##Value", ImGuiDataType_S64, &value))
                    {
                        commands.EnqueueSceneEdit(std::make_unique<SetComponentFieldCmd>(
                            entity, componentType, fieldIndex, SerializedValue{ static_cast<int64_t>(value) }));
                    }
                }
                else if (field.valueType == typeid(Vector3) || field.valueType == typeid(Quaternion))
                    DrawNumeric(entity, componentType, fieldIndex, field, current, commands);
                else
                    std::visit(DrawReadOnlyValueVisitor{}, current.m_value);
                ImGui::PopID();
            }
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

        // ImGui から増量を求められた時点で String の入力バッファを伸ばす
        if (ImGui::InputText("##Value", buffer.data(), buffer.capacity() + 1,
            ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackResize, ResizeText, &buffer))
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
