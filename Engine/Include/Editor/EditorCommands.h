/*=============================================================================

 File   : EditorCommands.h
 Desc   : Editor の変更要求と Undo／Redo の履歴を管理する。

------------------------------------------------------------------------------

 Date   : 2026/11/30
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _EDITOR_COMMANDS_H_
#define _EDITOR_COMMANDS_H_

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

#include "API/MaterialPropertyValue.h"
#include "API/EntityAPI.h"
#include "ECS/ComponentRegistry.h"

namespace Hestia
{
    struct GameRuntimeAPI;
    class EditorCommandHistory;

    /// @brief World への適用と履歴の処理結果
    enum class EditorCommandResult
    {
        Applied,
        NoChange,
        Rejected,
        Expired
    };

    /// @brief Editor が実行キューと履歴で所有する可逆操作
    class IEditorCommand
    {
    public:
        virtual ~IEditorCommand() = default;

        /// @brief 対象と入力を確認し、変更を初回適用する
        virtual EditorCommandResult Execute() = 0;
        /// @brief 対象と現在値を確認し、記録した変更前の状態へ戻す
        virtual EditorCommandResult Undo() = 0;
        /// @brief 対象と現在値を確認し、記録した変更後の状態を適用する
        virtual EditorCommandResult Redo() = 0;
        /// @brief 適用後に Undo 履歴へ記録する操作なら true。
        virtual bool CanUndo() const noexcept { return true; }

    private:
        friend class EditorCommandHistory;
        // Redo の前に、再展開された Entity を参照するコマンドだけが Handle を更新する
        virtual bool ResolveEntities(const EditorCommandHistory&) { return true; }
    };

    /// @brief Component の登録済みフィールドを変更する
    class SetComponentFieldCmd final : public IEditorCommand
    {
    public:
        /// @brief 編集対象と Inspector で入力された値を保持する
        SetComponentFieldCmd(EntityHandle entity, ComponentTypeId componentType, std::size_t fieldIndex,
            SerializedValue value);
        EditorCommandResult Execute() override;
        EditorCommandResult Undo() override;
        EditorCommandResult Redo() override;

    private:
        friend class EditorCommandHistory;

        enum class FieldChange { FirstEdit, ContinueEdit, Undo, Redo };

        bool ResolveEntities(const EditorCommandHistory& history) override;
        EditorCommandResult Continue(const SetComponentFieldCmd& next);
        bool HasChange() const;
        EditorCommandResult ApplyValue(const SerializedValue& value, const SerializedValue* expected,
            FieldChange change);

        EntityHandle m_entity;
        ComponentTypeId m_componentType;
        std::size_t m_fieldIndex;
        SerializedValue m_after;
        std::optional<SerializedValue> m_before;
    };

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
        EditorCommandResult CreateInstance(std::vector<EntityHandle>& instance);
        static std::vector<EntityHandle> CollectInstance(EntityHandle root);

        AssetGuid m_prefab;
        EntityHandle m_parent;
        EditorCommandHistory& m_history;
        std::vector<EntityHandle> m_instance;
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

    /// @brief 既存 Material の型付き Property を設定する
    class SetMaterialPropertyCmd final : public IEditorCommand
    {
    public:
        SetMaterialPropertyCmd(AssetGuid material, MaterialPropertyID property, MaterialPropertyValue value);
        EditorCommandResult Execute() override;
        EditorCommandResult Undo() override;
        EditorCommandResult Redo() override;

    private:
        friend class EditorCommandHistory;
        EditorCommandResult Apply(const MaterialPropertyValue& value, const MaterialPropertyValue* expected);
        EditorCommandResult Continue(const SetMaterialPropertyCmd& next);
        bool HasChange() const;

        AssetGuid m_material;
        MaterialPropertyID m_property;
        MaterialPropertyValue m_after;
        std::optional<MaterialPropertyValue> m_before;
        AssetGuid m_shader;
    };

    /// @brief Shader を差し替え、Undo で旧 Shader 固有の値も復元する
    class SetMaterialShaderCmd final : public IEditorCommand
    {
    public:
        SetMaterialShaderCmd(AssetGuid material, AssetGuid shader);
        EditorCommandResult Execute() override;
        EditorCommandResult Undo() override;
        EditorCommandResult Redo() override;

    private:
        friend class EditorCommandHistory;
        EditorCommandResult Apply(AssetGuid target, AssetGuid expected, bool restore);

        AssetGuid m_material;
        AssetGuid m_before;
        AssetGuid m_after;
        std::vector<MaterialPropertyValue> m_previousValues;
    };

    /// @brief ラムダが保持する状態を使って可逆操作を実行する
    class LambdaEditorCommand final : public IEditorCommand
    {
    public:
        using Action = std::function<EditorCommandResult()>;

        /// @brief 各操作を担当する 3 つのラムダを所有する
        /// @param execute 変更を初めて適用する処理
        /// @param undo 記録しておいた変更前の状態に戻す処理
        /// @param redo 記録しておいた変更後の状態を適用する処理
        LambdaEditorCommand(Action execute, Action undo, Action redo);
        EditorCommandResult Execute() override;
        EditorCommandResult Undo() override;
        EditorCommandResult Redo() override;

    private:
        Action m_execute;
        Action m_undo;
        Action m_redo;
    };

    /// @brief 操作のキューと現在の World に対する履歴を所有する
    class EditorCommandHistory
    {
    public:
        /// @brief コマンドの所有権を受け取り、実行を予約する
        /// @param command 次の反映時点で実行する操作
        /// @param name 失効や適用拒否の通知に添える操作名
        void Enqueue(std::unique_ptr<IEditorCommand> command, std::string name = {});
        /// @brief Scene の永続化対象を変更するコマンドを予約する
        void EnqueueSceneEdit(std::unique_ptr<IEditorCommand> command, std::string name = {});
        /// @brief フィールド変更を積む。非 0 の dragId は同一ドラッグ内で共通
        void EnqueueFieldEdit(std::unique_ptr<SetComponentFieldCmd> command, std::size_t dragId);
        /// @brief Material の Property 編集を予約し、ドラッグ中は履歴をまとめる
        void EnqueueMaterialEdit(std::unique_ptr<SetMaterialPropertyCmd> command, std::size_t dragId);
        /// @brief Material の Shader 差し替えを予約する
        void EnqueueMaterialEdit(std::unique_ptr<SetMaterialShaderCmd> command);
        /// @brief Undo を予約する
        void RequestUndo();
        /// @brief Redo を予約する
        void RequestRedo();
        /// @brief World の読み取り終了後に保留キューを順に処理する
        /// @param onChange 成功した編集の保存対象を通知する。空 GUID は現在の Scene
        void ApplyPending(const std::function<void(AssetGuid)>& onChange = {});
        /// @brief 現在の World に対する要求と履歴を破棄する
        void Reset();
        /// @brief 生存する Handle を確認し、Prefab の再展開で差し替わっていた場合は更新する
        bool ResolveEntity(EntityHandle& entity) const;

        bool CanUndo() const noexcept { return !m_undo.empty(); }
        bool CanRedo() const noexcept { return !m_redo.empty(); }
        const std::string& GetStatus() const noexcept { return m_status; }

    private:
        friend class InstantiatePrefabCmd;
        struct Entry
        {
            std::unique_ptr<IEditorCommand> m_command;
            std::size_t m_dragId = 0;
            std::string m_name;
            std::optional<AssetGuid> m_saveTarget;
            EditorCommandResult (*m_continue)(IEditorCommand&, const IEditorCommand&, bool&) = nullptr;
        };

        struct UndoRequest {};
        struct RedoRequest {};
        using Request = std::variant<Entry, UndoRequest, RedoRequest>;

        template<class Command>
        void EnqueueDrag(std::unique_ptr<Command> command, std::size_t dragId, AssetGuid target, std::string name);
        void Execute(Entry entry, const std::function<void(AssetGuid)>& onChange);
        void MoveHistory(bool undo, const std::function<void(AssetGuid)>& onChange);
        void ShowResult(EditorCommandResult result, const std::string& name);

        std::vector<Request> m_pending;
        std::vector<Entry> m_undo;
        std::vector<Entry> m_redo;
        std::unordered_map<EntityHandle, EntityHandle, EntityHandleHash> m_nextEntities;
        std::size_t m_dragId = 0;
        std::size_t m_interruptedDragId = 0;
        std::string m_status;
    };
}

#endif // _EDITOR_COMMANDS_H_
