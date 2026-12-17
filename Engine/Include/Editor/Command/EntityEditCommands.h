/*=============================================================================

 File   : EntityEditCommands.h
 Desc   : Entity の値と Component、Script の編集を扱う

------------------------------------------------------------------------------

 Date   : 2026/12/06
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _ENTITY_EDIT_COMMANDS_H_
#define _ENTITY_EDIT_COMMANDS_H_

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "API/AssetTypes.h"
#include "API/EntityAPI.h"
#include "API/EntityHandle.h"
#include "ECS/ComponentRegistry.h"
#include "Editor/Command/IEditorCommand.h"
#include "Serialize/SerializedEntity.h"

namespace Hestia
{
    struct GameRuntimeAPI;

    /// @brief Script の一項目を、Entity・型 GUID・名前で指定して変更する。
    class SetScriptFieldCmd final : public IEditorCommand
    {
    public:
        /// @brief 編集対象と書き込む値を保持する。Runtime は Editor の履歴より長く生存する。
        SetScriptFieldCmd(const GameRuntimeAPI& api, void* runtime, EntityHandle entity, AssetGuid script,
            std::string name, SerializedValue value);
        EditorCommandResult Execute() override;
        EditorCommandResult Undo() override;
        EditorCommandResult Redo() override;

    private:
        bool ResolveEntities(const EditorCommandHistory& history) override;
        EditorCommandResult Apply(const SerializedValue& value, const SerializedValue* expected);

        const GameRuntimeAPI& m_api;
        void* m_runtime;
        EntityHandle m_entity;
        AssetGuid m_script;
        std::string m_name;
        SerializedValue m_after;
        std::optional<SerializedValue> m_before;
    };

    /// @brief Entity 本体の Active を通常の通知経路で変更する
    class SetEntityActiveCmd final : public IEditorCommand
    {
    public:
        /// @brief 対象 Entity と入力された Active を保持する
        SetEntityActiveCmd(EntityHandle entity, bool active);
        EditorCommandResult Execute() override;
        EditorCommandResult Undo() override;
        EditorCommandResult Redo() override;

    private:
        bool ResolveEntities(const EditorCommandHistory& history) override;
        std::optional<bool> ReadActive() const;
        EditorCommandResult WriteActive(bool current, bool value);

        EntityHandle m_entity;
        bool m_after;
        std::optional<bool> m_before;
    };

    /// @brief Static切り替えの影響を受けるEntityを一括で編集する
    class SetEntityStaticCmd final : public IEditorCommand
    {
    public:
        /// @brief 対象Entityと入力されたStaticを保持する
        SetEntityStaticCmd(EntityHandle entity, bool isStatic);
        EditorCommandResult Execute() override;
        EditorCommandResult Undo() override;
        EditorCommandResult Redo() override;

    private:
        bool ResolveEntities(const EditorCommandHistory& history) override;
        EditorCommandResult Apply(bool isStatic);

        EntityHandle m_entity;
        bool m_after;
        std::vector<EntityHandle> m_changed; // 変更前の値は全件で !m_after
    };

    /// @brief Process の要求を満たすために必要な Component だけを追加する
    class AddProcessCmd final : public IEditorCommand
    {
    public:
        AddProcessCmd(EntityHandle entity, ProcessHandle process);
        EditorCommandResult Execute() override;
        EditorCommandResult Undo() override;
        EditorCommandResult Redo() override;

    private:
        bool ResolveEntities(const EditorCommandHistory& history) override;

        EntityHandle m_entity;
        ProcessHandle m_process;
        std::vector<ComponentTypeId> m_added;
    };

    /// @brief Process 固有の Component を取り除き、Undo 用に値を保持する
    class RemoveProcessCmd final : public IEditorCommand
    {
    public:
        RemoveProcessCmd(EntityHandle entity, ProcessHandle process);
        EditorCommandResult Execute() override;
        EditorCommandResult Undo() override;
        EditorCommandResult Redo() override;

    private:
        bool ResolveEntities(const EditorCommandHistory& history) override;
        EditorCommandResult Remove(bool redo);

        EntityHandle m_entity;
        ProcessHandle m_process;
        std::vector<ComponentSnapshot> m_removed;
    };

    /// @brief Edit 中の Entity に指定 GUID の Script を追加する
    class AddScriptCmd final : public IEditorCommand
    {
    public:
        AddScriptCmd(const GameRuntimeAPI& api, void* runtime, EntityHandle entity, AssetGuid script);
        EditorCommandResult Execute() override;
        EditorCommandResult Undo() override;
        EditorCommandResult Redo() override;

    private:
        bool ResolveEntities(const EditorCommandHistory& history) override;

        const GameRuntimeAPI& m_api;
        void* m_runtime;
        EntityHandle m_entity;
        AssetGuid m_script;
    };

    /// @brief Entity の Script を解除し、Undo 用に全フィールドを保持する
    class RemoveScriptCmd final : public IEditorCommand
    {
    public:
        RemoveScriptCmd(const GameRuntimeAPI& api, void* runtime, EntityHandle entity, AssetGuid script);
        EditorCommandResult Execute() override;
        EditorCommandResult Undo() override;
        EditorCommandResult Redo() override;

    private:
        bool ResolveEntities(const EditorCommandHistory& history) override;

        const GameRuntimeAPI& m_api;
        void* m_runtime;
        EntityHandle m_entity;
        AssetGuid m_script;
        std::optional<SerializedScript> m_removed;
    };
}

#endif // _ENTITY_EDIT_COMMANDS_H_
