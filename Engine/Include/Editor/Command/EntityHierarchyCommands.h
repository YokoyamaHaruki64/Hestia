/*=============================================================================

 File   : EntityHierarchyCommands.h
 Desc   : Entity 階層の作成、接続、複製、削除を扱う

------------------------------------------------------------------------------

 Date   : 2026/12/06
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _ENTITY_HIERARCHY_COMMANDS_H_
#define _ENTITY_HIERARCHY_COMMANDS_H_

#include <functional>
#include <optional>
#include <span>
#include <vector>

#include "API/AssetTypes.h"
#include "API/EntityHandle.h"
#include "Editor/Command/IEditorCommand.h"
#include "Serialize/SerializedEntity.h"

namespace Hestia
{
    struct GameRuntimeAPI;

    using EntityCreated = std::function<void(EntityHandle)>;

    enum class EditorEntityKind
    {
        Empty,
        Canvas,
        UI,
        UIImage,
        DirectionalLight,
        Volume
    };

    /// @brief 階層コマンドが保持する保存値、配置先、現在の実体の対応
    struct EntityHierarchyEdit
    {
        static std::optional<EntityHierarchyEdit> Capture(std::span<const EntityHandle> roots);
        EditorCommandResult Restore(EditorCommandHistory& history, const GameRuntimeAPI& api, void* runtime);
        EditorCommandResult Destroy(EditorCommandHistory& history);

        std::vector<SerializedEntity> data;
        std::vector<EntityHandle> parents;
        InstantiatedEntityHierarchies instances;
    };

    /// @brief 既定構成の Entity を指定した親の下に作成する
    class CreateEntityCmd final : public IEditorCommand
    {
    public:
        CreateEntityCmd(EntityHandle parent, EditorCommandHistory& history, EntityCreated onCreated = {},
            EditorEntityKind kind = EditorEntityKind::Empty);
        EditorCommandResult Execute() override;
        EditorCommandResult Undo() override;
        EditorCommandResult Redo() override;

    private:
        EditorCommandResult Create();

        EntityHandle m_parent;
        EditorCommandHistory& m_history;
        EntityCreated m_onCreated;
        EditorEntityKind m_kind;
        EntityHandle m_created;
        std::optional<std::string> m_name;
    };

    /// @brief World TRS を維持して Hierarchy の親を変更する
    class ReparentEntityCmd final : public IEditorCommand
    {
    public:
        /// @brief 親の付け替えを準備する。空の parent はルートへの移動を表す
        /// @param entity 移動する Entity
        /// @param parent 設定する親
        ReparentEntityCmd(EntityHandle entity, EntityHandle parent);
        EditorCommandResult Execute() override;
        EditorCommandResult Undo() override;
        EditorCommandResult Redo() override;

    private:
        bool ResolveEntities(const EditorCommandHistory& history) override;
        std::optional<EntityHandle> ReadParent() const;
        EditorCommandResult RestoreParent(EntityHandle expected, EntityHandle parent);

        EntityHandle m_entity;
        EntityHandle m_parent;
        std::optional<EntityHandle> m_previousParent;
        std::vector<EntityHandle> m_clearedStatic;
    };

    /// @brief Prefab を配置し、Undo で生成した階層を取り除く
    class InstantiatePrefabCmd final : public IEditorCommand
    {
    public:
        InstantiatePrefabCmd(AssetGuid prefab, EntityHandle parent, EditorCommandHistory& history);
        EditorCommandResult Execute() override;
        EditorCommandResult Undo() override;
        EditorCommandResult Redo() override;

    private:
        bool ResolveEntities(const EditorCommandHistory& history) override;
        bool ResolveUndoEntities(const EditorCommandHistory& history) override;
        EditorCommandResult CreateInstance(std::vector<EntityHandle>& instance);

        AssetGuid m_prefab;
        EntityHandle m_parent;
        EditorCommandHistory& m_history;
        std::vector<EntityHandle> m_instance;
    };

    /// @brief 指定階層を元の親の下へ複製する
    class DuplicateEntitiesCmd final : public IEditorCommand
    {
    public:
        DuplicateEntitiesCmd(std::vector<EntityHandle> roots, EditorCommandHistory& history,
            const GameRuntimeAPI& api, void* runtime, EntityCreated onCreated = {});
        EditorCommandResult Execute() override;
        EditorCommandResult Undo() override;
        EditorCommandResult Redo() override;

    private:
        std::vector<EntityHandle> m_roots;
        EditorCommandHistory& m_history;
        const GameRuntimeAPI& m_api;
        void* m_runtime;
        EntityCreated m_onCreated;
        EntityHierarchyEdit m_edit;
    };

    /// @brief Clipboard から受け取った階層を指定した親の下へ貼り付ける
    class PasteEntitiesCmd final : public IEditorCommand
    {
    public:
        PasteEntitiesCmd(std::vector<SerializedEntity> data, EntityHandle parent, EditorCommandHistory& history,
            const GameRuntimeAPI& api, void* runtime, EntityCreated onCreated = {});
        EditorCommandResult Execute() override;
        EditorCommandResult Undo() override;
        EditorCommandResult Redo() override;

    private:
        EditorCommandHistory& m_history;
        const GameRuntimeAPI& m_api;
        void* m_runtime;
        EntityCreated m_onCreated;
        EntityHierarchyEdit m_edit;
    };

    /// @brief 指定階層を削除し、Undo で元の親の下へ復元する
    class DeleteEntitiesCmd final : public IEditorCommand
    {
    public:
        DeleteEntitiesCmd(std::vector<EntityHandle> roots, EditorCommandHistory& history,
            const GameRuntimeAPI& api, void* runtime);
        EditorCommandResult Execute() override;
        EditorCommandResult Undo() override;
        EditorCommandResult Redo() override;

    private:
        std::vector<EntityHandle> m_roots;
        EditorCommandHistory& m_history;
        const GameRuntimeAPI& m_api;
        void* m_runtime;
        EntityHierarchyEdit m_edit;
    };
}

#endif // _ENTITY_HIERARCHY_COMMANDS_H_
