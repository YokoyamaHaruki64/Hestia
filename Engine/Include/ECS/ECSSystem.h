/*=============================================================================

 File   : ECSSystem.h
 Desc   : Engine内のECS初期化とWorld操作のstatic入口を定義する。

------------------------------------------------------------------------------

 Date   : 2026/10/16
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _ECS_SYSTEM_H_
#define _ECS_SYSTEM_H_

#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <vector>

#include "API/ECSProcessAPI.h"
#include "ECS/ComponentRegistry.h"
#include "ECS/Component.h"
#include "ECS/ECSWorld.h"
#include "Transform/TransformData.h"

#include "Engine/Include/API/GameRuntimeAPI.h"

namespace Hestia
{
    struct Prefab;
#if HESTIA_EDITOR
    class InspectorBuilder;
    class InspectorLayout;
#endif
#if HESTIA_EDITOR || HESTIA_TEST
    /// @brief Editor の候補と Inspector の構築に使う登録済み Process
    struct EditorProcess
    {
        ProcessHandle m_handle;
        std::string_view m_name;
#if HESTIA_EDITOR
        InspectorLayout (*m_buildInspector)(InspectorBuilder) = nullptr;
#endif
    };

    /// @brief Process の要求を外すために削除できる Component と、削除できない理由
    struct EditorProcessRemoval
    {
        enum class Status { Available, Unavailable, RequiredOrShared, CannotCapture };
        Status m_status = Status::Unavailable;
        std::vector<ComponentTypeId> m_types;
    };
#endif
    /// @brief Scene の Entity 展開後に復元する Script。保存データは Scene から借用する。
    struct SceneScriptAttachment
    {
        EntityHandle m_entity;
        const SerializedScript* m_script;
    };
    struct ECSSettings
    {
        size_t m_chunkByteSize = 16 * 1024; // 16KB
    };

    /// @brief Engineが所有するComponentRegistryと単一ECSWorldの入口。
    class ECSSystem
    {
        friend class TransformProcess;
        friend class EntityHierarchy;
        friend class UITransformProcess;
        friend class SetEntityStaticCmd;
        friend class ReparentEntityCmd;

    public:
        ECSSystem();
        ~ECSSystem();

        ECSSystem(const ECSSystem&) = delete;
        ECSSystem& operator=(const ECSSystem&) = delete;

        /// @brief 内部ECSを初期化し、標準Componentを登録する。
        /// @param settings Chunk容量などのECS設定
        /// @return 初期化成功時はtrue
        bool Initialize(const ECSSettings& settings = {});

        /// @brief WorldとRegistryを解放する。未初期化でも安全。
        void Finalize();

        /// @brief GameRuntimeが使用するEntity操作の関数テーブルを作成する。
        static EntityAPI CreateEntityAPI() noexcept;

        /// @brief GameRuntime の接続に使う型付き Process API を借用する。
        const ECSProcessAPI& GetProcessAPI() const noexcept { return m_processAPI; }

        /// @brief 実際のActive設定変更を通知する関数を接続する。
        /// @param context 通知関数の非所有コンテキスト
        /// @param callback 通知関数。nullptrを指定すると接続を解除する
        static void SetEntityActiveChangedCallback(void* context,
            void (*callback)(void*, EntityHandle, bool)) noexcept;

        /// @brief Static の更新と解除を通知する。空 Handle は Scene 全消去、nullptr は切断
        /// @note 通知中は ECS に再入せず、反映は PreRender まで遅延する
        static void SetStaticEntityChangedCallback(void* context, void (*callback)(void*, EntityHandle)) noexcept;

        /// @brief 初期化中にComponent型と決定的な名前を登録する。
        /// @param name Component IDの生成に使うUTF-8名
        /// @return 登録成功時はComponentTypeId、それ以外は空
        template<class T>
        static std::optional<ComponentTypeId> RegisterComponent(std::string_view name)
        {
            if (s_instance == nullptr || !s_instance->m_isInitializing)
                return std::nullopt;

            return s_instance->m_registry.Register<T>(name);
        }

        /// @brief Entityを作成または生成待ちとして予約する。
        /// @return 成功時はEntityHandle、失敗時は無効Handle
        static EntityHandle CreateEntity();

        /// @brief 必須型を含む指定構成でEntityを生成または予約する
        /// @param componentTypes 必須型を含むすべての登録済みComponent型ID
        /// @return 成功時はEntityHandle、失敗時は無効Handle
        static EntityHandle CreateEntity(std::span<const ComponentTypeId> componentTypes);

        /// @brief 共通Componentと指定型を持つEntityを対象Archetypeへ直接生成
        /// @return 成功時はEntityHandle、未登録型や無効な構成では無効Handle
        template<class... Components>
        static EntityHandle CreateEntity()
        {
            const auto* registry = GetRegistry();
            if (registry == nullptr)
                return {};

            // 型を生成入口で解決し、既存の型ID指定による生成と検証へ渡す
            const std::array ids{ registry->GetId<Name>(), registry->GetId<Tag>(), registry->GetId<Layer>(),
                registry->GetId<TransformHierarchy>(), registry->GetId<Components>()... };
            if (!std::ranges::all_of(ids, [](const auto& id) { return id.has_value(); }))
            {
                Logger::Error("CreateEntity references an unregistered Component type");
                return {};
            }

            std::array<ComponentTypeId, sizeof...(Components) + 4> types;
            std::ranges::transform(ids, types.begin(), [](const auto& id) { return *id; });
            return CreateEntity(types);
        }

        /// @brief スクリーンスペースUIのルートCanvasを生成
        static EntityHandle CreateCanvas();

        /// @brief UI親の下に表示要素を持たないUI Entityを即時生成
        static EntityHandle CreateUI(EntityHandle parent);

        /// @brief UI親の下にUIImage付きのUI Entityを即時生成
        static EntityHandle CreateUIImage(EntityHandle parent);

        /// @brief Entityを生成取消または破棄予約する。
        /// @param handle 対象EntityのHandle
        /// @note Transformの子孫も同時に破棄予約する。実体の解放はEndFrame
        static void DestroyEntity(EntityHandle handle);

        /// @brief Handleに対応するEntityを借用する。
        /// @param handle 対象EntityのHandle
        /// @return 生存中Entityへの非所有ポインタ。無効Handle・生成待ちではnullptr
        /// @note 構造変更でポインタは無効になるため、長期保持にはHandleを使う
        static Entity* GetEntity(EntityHandle handle) noexcept;

#if HESTIA_EDITOR || HESTIA_TEST
        /// @brief 生存 Entity の現在行を Editor の走査・フィールド操作中だけ借用する
        /// @param handle 対象 Entity
        /// @return 破棄予約済み、生成待ち、無効 Handle の場合は nullptr
        static const EntitySlot* GetLiveEntitySlot(EntityHandle handle) noexcept;
#endif
#if HESTIA_EDITOR || HESTIA_TEST
        /// @brief Inspector で追加できる Process の登録一覧を借用する
        static std::span<const EditorProcess> GetEditorProcesses() noexcept;
        /// @brief 既存の Process 追加経路を使い、追加した Component の型だけを返す
        /// @return 追加不要は空の配列、操作失敗は nullopt
        static std::optional<std::vector<ComponentTypeId>> AddEditorProcess(EntityHandle entity, ProcessHandle process);
        /// @brief 現在の構成から Process の削除可否と、削除対象の型を取得する
        static EditorProcessRemoval GetEditorProcessRemoval(EntityHandle entity, ProcessHandle process);
        /// @brief 指定した Component の値を履歴へコピーする。取得不能なら nullopt
        static std::optional<std::vector<ComponentSnapshot>> CaptureEditorComponents(EntityHandle entity,
            std::span<const ComponentTypeId> types);
        /// @brief 指定した Component だけを取り除く
        static bool RemoveEditorComponents(EntityHandle entity, std::span<const ComponentTypeId> types);
        /// @brief 記録した値で不足している Component を復元する。すでに存在する型があれば失敗する
        static bool RestoreEditorComponents(EntityHandle entity, std::span<const ComponentSnapshot> snapshots);
#endif

        /// @brief 生存中のEntityからComponent構成と保存フィールドを取得する
        /// @param handle 現在のWorld内の対象Entity
        /// @return 取得したスナップショット。対象が無効か参照できない場合は空
        static std::optional<SerializedEntity> SerializeEntity(EntityHandle handle);

        /// @brief ルートと子孫のスナップショットを取得する。失敗時は空
        static std::optional<SerializedEntity> SaveEntity(EntityHandle root);
        /// @brief 取得済みのScript型参照を使って階層を保存する。
        static std::optional<SerializedEntity> SaveEntity(EntityHandle root, const SerializedScriptsByEntity& scripts);
        /// @brief Engineが所有するGameRuntimeの照会を、利用期間だけ借用する。
        static void BindScriptAttachmentQuery(void* runtime, ScriptAttachmentQuery query) noexcept;
        /// @brief 対象 Entity の型参照と、必要なら保存用のフィールド差分を取得する。
        static std::optional<SerializedScriptsByEntity> QueryScriptAttachments(std::span<const EntityHandle> entities,
            ScriptQueryMode mode = ScriptQueryMode::AttachmentsOnly);
        /// @brief 指定された全Componentを持つArchetypeを構造変更まで借用する。
        static std::vector<const Archetype*> QueryArchetypes(std::span<const ComponentTypeId> required);
        /// @brief Script終了処理を済ませ、登録を残したままWorldを空にする。
        static bool ClearSceneEntities(void* context, void (*clearScripts)(void*));
        /// @brief 全ルートを展開し、新しいHandleとScript型の対応を返す。
        static bool InstantiateScene(std::span<const SerializedEntity> roots,
            std::vector<SceneScriptAttachment>& scripts, std::span<const EntityHandle> parents = {},
            InstantiatedEntityHierarchies* result = nullptr);

        /// @brief YAML入出力で参照する登録情報を借用する。ECS未初期化時はnullptr
        static const ComponentRegistry* GetRegistry() noexcept;

        /// @brief Prefabを即時展開し、ルートHandleを返す。失敗時は無効Handle
        static EntityHandle Instantiate(const Prefab& prefab);
        static EntityHandle Instantiate(AssetHandle<Prefab> handle);
        /// @brief 展開するルートのLocal TRSを指定する
        static EntityHandle Instantiate(const Prefab& prefab,
            const Vector3& position, const Quaternion& rotation, const Vector3& scale);
        static EntityHandle Instantiate(AssetHandle<Prefab> handle,
            const Vector3& position, const Quaternion& rotation, const Vector3& scale);

        /// @brief EntityのActive設定を変更し、変更した場合だけ通知する。
        /// @return 設定を受理した場合はtrue、操作できないEntityはfalse
        static bool SetActive(EntityHandle handle, bool active);

        /// @brief ONは対象・祖先・子孫をStaticに、OFFは対象・子孫をDynamicにする
        /// @return 反映成功または変更なし: true / 無効な対象や即時変更できない状態: false
        static bool SetStatic(EntityHandle handle, bool isStatic);

        /// @brief 生存中のEntityがStaticTagを持つ場合にtrue
        static bool IsStatic(EntityHandle handle);

        /// @brief Handleに対応するComponentを借用する。
        /// @param handle 対象EntityのHandle
        /// @return Componentへの非所有ポインタ。Entity無効またはComponent不在ではnullptr
        /// @note 構造変更でポインタは無効になるため、長期保持にはHandleを使う
        template<class T>
        static T* GetComponent(EntityHandle handle) noexcept
        {
            return s_instance == nullptr ? nullptr : s_instance->m_world.GetComponent<T>(handle);
        }

        /// @brief 生存中のEntityに指定Tagがあればtrue
        template<class T>
        static bool HasTag(EntityHandle handle)
        {
            return s_instance && s_instance->m_world.HasTag<T>(handle);
        }

        /// @brief Tagを追加する。Process内では反映を予約する
        /// @note StaticTagの変更は階層を即時に更新できるときにSetStaticで行う
        template<class T>
        static bool AddTag(EntityHandle handle)
        {
            if constexpr (std::is_same_v<std::remove_cv_t<T>, StaticTag>)
                return SetStatic(handle, true);
            else
                return s_instance && s_instance->m_world.AddTag<T>(handle);
        }

        /// @brief Tagを取り除く。Process内では反映を予約する
        /// @note StaticTagの変更は階層を即時に更新できるときにSetStaticで行う
        template<class T>
        static bool RemoveTag(EntityHandle handle)
        {
            if constexpr (std::is_same_v<std::remove_cv_t<T>, StaticTag>)
                return SetStatic(handle, false);
            else
                return s_instance && s_instance->m_world.RemoveTag<T>(handle);
        }

        /// @brief EntityにProcess要求Componentを追加する。
        template<auto Function>
        static void AddProcess(EntityHandle handle)
        {
            if (s_instance == nullptr)
                Logger::Error("ECSSystem::AddProcess called while ECS is unavailable");
            else
                s_instance->m_world.AddProcess(handle, ProcessKey<Function>);
        }

        /// @brief Entityから他Processに不要なProcess要求Componentを削除する。
        template<auto Function>
        static void RemoveProcess(EntityHandle handle)
        {
            s_instance == nullptr ?
                Logger::Error("ECSSystem::RemoveProcess called while ECS is unavailable") :
                s_instance->m_world.RemoveProcess(handle, ProcessKey<Function>);
        }

        /// @brief 指定phaseのProcessを実行する。
        /// @param phase 実行するProcessのphase
        static void Run(ECSProcessPhase phase)
        {
            if (s_instance == nullptr)
                Logger::Error("ECSSystem::Run called while ECS is unavailable");
            else
                s_instance->RunImpl(phase);
        }

        /// @brief 破棄予約済みEntityを実際に破棄する。
        static void EndFrame()
        {
            if (s_instance == nullptr)
                Logger::Error("ECSSystem::EndFrame called while ECS is unavailable");
            else
                s_instance->EndFrameImpl();
        }

        /// @brief 指定phaseのProcessを実行する。
        void RunImpl(ECSProcessPhase phase);

        /// @brief 破棄予約済みEntityを実際に破棄する。
        void EndFrameImpl();

    private:
        static EntityHandle CreateUI(EntityHandle parent, bool withImage);
        EntityHandle InstantiateImpl(const Prefab& prefab,
            const Vector3* position, const Quaternion* rotation, const Vector3* scale);
        EntityHandle InstantiateNode(const SerializedEntity& source, EntityHandle parent,
            const Vector3* position = nullptr, const Quaternion* rotation = nullptr, const Vector3* scale = nullptr,
            std::vector<SceneScriptAttachment>* sceneScripts = nullptr,
            std::vector<EntityHandle>* entities = nullptr);
        static bool SetStatic(ECSWorld& world, EntityHandle handle, bool isStatic,
            std::vector<EntityHandle>* changed = nullptr);
        static std::vector<EntityHandle> CollectStaticChanges(ECSWorld& world, EntityHandle handle, bool isStatic);
        static bool ApplyStaticChanges(ECSWorld& world, std::span<const EntityHandle> entities, bool isStatic);
        bool NormalizeStaticHierarchy(EntityHandle root);

        EntityHandle FailPrefabNode(EntityHandle handle, std::string_view reason);
        /// @brief Initialize中に標準Componentを登録してWorldを初期化する
        bool RegisterECS();

        template<class Process>
            requires requires(const ComponentRegistry& registry)
            {
                ECSProcessFunctionTraits<decltype(&Process::Run)>::BuildRequirements(registry);
            }
        bool RegisterProcess(ECSProcessPhase phase, [[maybe_unused]] std::string_view name)
        {
            // 型付きの Run を既存の Chunk 単位の実行経路へ登録する
            if (!m_world.RegisterProcess<&Process::Run, typename ECSDetail::ProcessComponents<Process>::Type>(phase))
                return false;

#if HESTIA_EDITOR || HESTIA_TEST
            // Layout の構築は Editor 初期化に任せ、登録済み Handle と任意の関数を渡す
            EditorProcess registered{ { m_world.m_processes.size() - 1 }, name };
#if HESTIA_EDITOR
            if constexpr (requires { &Process::BuildInspector; })
                registered.m_buildInspector = &Process::BuildInspector;
#endif
            m_editorProcesses.push_back(registered);
#endif
            return true;
        }

        template<class API, class Process>
        bool RegisterGameProcess(ECSProcessPhase phase, std::string_view name)
        {
            auto& binding = m_processAPI.Get<API>();
            if (binding.m_process.IsValid() || !RegisterProcess<Process>(phase, name))
                return false;

            // ECS の登録が成功してから、追加・検索に使うインデックスを公開する
            binding.m_process = { m_world.m_processes.size() - 1 };
            return true;
        }

        ECSProcessInvoke ResolveProcess(ProcessHandle process) const noexcept;

        ComponentRegistry m_registry;
        ECSWorld m_world;
        void* m_scriptRuntime = nullptr;
        ScriptAttachmentQuery m_scriptQuery = nullptr;
        ECSProcessAPI m_processAPI;
#if HESTIA_EDITOR || HESTIA_TEST
        std::vector<EditorProcess> m_editorProcesses;
#endif
        bool m_isInitializing = false;
        bool m_isInitialized = false;

        static ECSSystem* s_instance;
    };
}

#endif // _ECS_SYSTEM_H_
