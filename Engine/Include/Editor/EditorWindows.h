/*=============================================================================

 File   : EditorWindows.h
 Desc   : GameWindow、Hierarchy、Inspector の表示と入力状態を管理する。

------------------------------------------------------------------------------

 Date   : 2026/11/30
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _EDITOR_WINDOWS_H_
#define _EDITOR_WINDOWS_H_

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

#include "Editor/EditorCommands.h"
#include "Editor/EditorWindow.h"
#include "Editor/Profiler.h"
#include "Graphics/DX12Object.h"
#include "Utility/Include/Math/Quaternion.h"
#include "Utility/Include/Math/Vector2.h"

namespace Hestia
{
    class Editor;

    /// @brief Asset の参照欄を描画し、型が合うドロップを GUID に反映する
    bool DrawAssetReference(AssetGuid& guid, AssetType expected, bool editable, bool clearable, Editor* editor = nullptr);

    /// @brief SceneColor を表示して次に使う 16:9 の描画サイズを保持する
    class GameWindow : public EditorWindow
    {
    public:
        GameWindow() : EditorWindow(EditorWindowKind::Game, "Game") {}
        void Draw(std::uint64_t textureId);
        Vector2 GetScreenSize() const { return m_screenSize; }
        unsigned int GetViewportId() const { return m_viewportId; }

    private:
        Vector2 m_screenSize{ 1600.0f, 900.0f };
        unsigned int m_viewportId = 0;
    };

    /// @brief SceneWindow が次の描画へ渡すサイズ、表示先、カメラ定数
    struct SceneViewRequest
    {
        Vector2 m_size;
        unsigned int m_viewportId;
        CameraConstants m_camera;
    };

    /// @brief Editor 専用のカメラから現在の World を表示する
    class SceneWindow : public EditorWindow
    {
    public:
        SceneWindow() : EditorWindow(EditorWindowKind::Scene, "Scene") {}
        /// @brief Scene を表示し、入力を次の描画要求に反映する
        void Draw(std::uint64_t textureId);
        const std::optional<SceneViewRequest>& GetRequest() const noexcept { return m_request; }
        bool HasCameraInput() const noexcept { return m_dragButton != -1; }

    private:
        void UpdateCamera(bool hovered);

        Vector3 m_position{ 440.0f, 275.0f, -820.0f };
        Quaternion m_rotation = Quaternion::LookRotation(-m_position);
        std::optional<SceneViewRequest> m_request;
        int m_dragButton = -1;
    };

    /// @brief 現在の Scene にある Entity の親子関係を表示する
    class HierarchyWindow : public EditorWindow
    {
    public:
        HierarchyWindow() : EditorWindow(EditorWindowKind::Hierarchy, "Hierarchy") {}
        /// @brief ツリーに対する入力を選択 Handle に反映する
        void Draw(EditorCommandHistory& commands, bool editing, bool sceneEditing);
        EntityHandle GetSelection() const noexcept { return m_selected; }
        /// @brief World の再構築時に選択と開閉状態を破棄する
        void Reset();

    private:
        struct Row
        {
            EntityHandle m_entity;
            int m_depth;
        };

        void OnStateChanged(EditorWindowState state) override;
        void ResetSelection() noexcept { m_selected = {}; }
        void CollectRows();
        void AppendRows(EntityHandle entity, int depth);
        void DrawRow(const Row& row, EditorCommandHistory& commands, bool sceneEditing);
        void AcceptDrop(EntityHandle parent, EditorCommandHistory& commands, bool sceneEditing);

        EntityHandle m_selected;
        std::unordered_set<EntityHandle, EntityHandleHash> m_expanded;
        std::vector<EntityHandle> m_roots;
        std::vector<Row> m_rows;
    };

    /// @brief 選択 Entity の Component を表示して、編集コマンドを発行する
    class InspectorWindow : public EditorWindow
    {
    public:
        InspectorWindow() : EditorWindow(EditorWindowKind::Inspector, "Inspector") {}
        /// @brief Entity の現在値を表示し、World の変更を保留キューへ積む
        void Draw(Editor& editor, EntityHandle entity, EditorCommandHistory& commands,
            const GameRuntimeAPI* scriptAPI, void* scriptRuntime, bool editing, bool sceneEditing);
        /// @brief 選択変更や Scene 切り替えで編集中の値を破棄する
        void Reset();

    private:
        struct TextEdit
        {
            ComponentTypeId m_componentType;
            std::size_t m_fieldIndex;
            std::string m_buffer;
        };

        struct NumericEdit
        {
            ComponentTypeId m_componentType;
            std::size_t m_fieldIndex;
            std::size_t m_dragId;
            std::array<float, 3> m_axes;
        };

        void DrawEntity(Editor& editor, EntityHandle entity, EditorCommandHistory& commands,
            const GameRuntimeAPI* scriptAPI, void* scriptRuntime, bool sceneEditing);
        void DrawScripts(Editor& editor, EntityHandle entity, EditorCommandHistory& commands,
            const GameRuntimeAPI& api, void* runtime);
        void DrawAddActions(EntityHandle entity, EditorCommandHistory& commands, const GameRuntimeAPI& api, void* runtime);
        void DrawText(EntityHandle entity, ComponentTypeId componentType, std::size_t fieldIndex,
            std::string current, EditorCommandHistory& commands);
        void DrawNumeric(EntityHandle entity, ComponentTypeId componentType, std::size_t fieldIndex,
            const SerializeFieldDescriptor& field, const SerializedValue& current,
            EditorCommandHistory& commands);

        EntityHandle m_entity;
        std::array<char, 128> m_addSearch{};
        std::optional<TextEdit> m_textEdit;
        bool m_textDrawn = false;
        std::optional<NumericEdit> m_numericEdit;
        std::size_t m_nextDragId = 0;
        bool m_numericDrawn = false;
    };

    /// @brief 確定した Profiler の履歴と、系列ごとの表示状態を管理する。
    class PerformanceWindow : public EditorWindow
    {
    public:
        PerformanceWindow() : EditorWindow(EditorWindowKind::Performance, "Performance") { m_visibleSeries.fill(true); }
        void Draw();

    private:
        std::array<bool, Profiler::SECTION_COUNT> m_visibleSeries{};
    };
}

#endif // _EDITOR_WINDOWS_H_
