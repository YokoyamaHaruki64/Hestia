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
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <vector>

#include "API/ECSProcessAPI.h"
#include "ECS/ComponentRegistry.h"
#include "ECS/Component.h"
#include "ECS/ECSWorld.h"
#include "ECSComponents/Transform/TransformData.h"

#include "GameCore/Include/API/GameRuntimeAPI.h"

namespace Hestia
{
    struct Prefab;
#if HESTIA_EDITOR
    class InspectorBuilder;
    class InspectorLayout;
#endif
    /// @brief Process の一覧と Inspector の構築に使う登録済み Process
    struct RegisteredProcess
    {
        ProcessHandle handle;
        std::string_view name;
#if HESTIA_EDITOR
        InspectorLayout (*buildInspector)(InspectorBuilder) = nullptr;
#endif
    };

    /// @brief Process の要求を外すために削除できる Component と、削除できない理由
    struct ProcessRemoval
    {
        enum class Status { Available, Unavailable, RequiredOrShared, CannotCapture };
        Status status = Status::Unavailable;
        std::vector<ComponentTypeId> types;
    };

    struct ECSSettings
    {
        size_t chunkByteSize = 16 * 1024; // 16KB
    };

    /// @brief Engineが所有するComponentRegistryと単一ECSWorldの入口。
    class ECSSystem
    {
    public:
        ECSSystem();
        ~ECSSystem();

        ECSSystem(const ECSSystem&) = delete;
        ECSSystem& operator=(const ECSSystem&) = delete;

        /// @brief 内部ECSを初期化し、標準Componentを登録する。
        /// @param settings Chunk容量などのECS設定
        /// @pre 未初期化で、別のinstanceが稼働していない。標準Componentを登録できない場合はFatalで終了する
        void Initialize(const ECSSettings& settings = {});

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

            // 型を生成入口で解決し、既存の型ID指定による生成と検証へ渡す
            const std::array ids{ registry->GetId<Name>(), registry->GetId<Tag>(), registry->GetId<Layer>(),
                registry->GetId<TransformHierarchy>(), registry->GetId<TransformVersion>(),
                registry->GetId<Components>()... };
            if (!std::ranges::all_of(ids, [](const auto& id) { return id.has_value(); }))
            {
                Logger::Error("CreateEntity references an unregistered Component type");
                return {};
            }

            std::array<ComponentTypeId, sizeof...(Components) + 5> types;
            std::ranges::transform(ids, types.begin(), [](const auto& id) { return *id; });
            return CreateEntity(types);
        }


        /// @brief Entityを生成取消または破棄予約する。
        /// @param handle 対象EntityのHandle
        /// @note Transformの子孫も同時に破棄予約する。実体の解放はEndFrame
        static void DestroyEntity(EntityHandle handle);

        /// @brief 生存中で破棄予約されていない Entity なら true
        static bool IsLive(EntityHandle handle) noexcept;
        /// @brief 生存中の Entity が Active なら true
        static bool IsActive(EntityHandle handle) noexcept;
        /// @brief Process の実行中や変更の反映中など、構造変更を即時に反映できない間は true
        static bool IsStructureLocked() noexcept;

        /// @brief 生存 Entity の現在行を走査・フィールド操作中だけ借用する
        /// @param handle 対象 Entity
        /// @return 破棄予約済み、生成待ち、無効 Handle の場合は nullptr
        static const EntitySlot* GetLiveEntitySlot(EntityHandle handle) noexcept;
        /// @brief 登録済みの Process の一覧を借用する
        static std::span<const RegisteredProcess> GetProcesses() noexcept;
        /// @brief Process の要求する Component を追加し、増えた型だけを返す
        /// @return 追加不要は空の配列、操作失敗は nullopt
        static std::optional<std::vector<ComponentTypeId>> AddProcess(EntityHandle entity, ProcessHandle process);
        /// @brief 現在の構成から Process の削除可否と、削除対象の型を取得する
        static ProcessRemoval GetProcessRemoval(EntityHandle entity, ProcessHandle process);
        /// @brief 指定した Component の値を退避する。取得不能なら nullopt
        static std::optional<std::vector<ComponentSnapshot>> CaptureComponents(EntityHandle entity,
            std::span<const ComponentTypeId> types);
        /// @brief 指定した Component だけを取り除く
        static bool RemoveComponents(EntityHandle entity, std::span<const ComponentTypeId> types);
        /// @brief 退避した値で不足している Component を復元する。すでに存在する型があれば失敗する
        static bool RestoreComponents(EntityHandle entity, std::span<const ComponentSnapshot> snapshots);

        /// @brief 指定された全Componentを持つArchetypeを構造変更まで借用する。
        static std::vector<const Archetype*> QueryArchetypes(std::span<const ComponentTypeId> required);
        /// @brief 指定した Component を持つ Entity の数。Chunk の件数を足すだけで、行には触れない
        template<class T>
        static std::size_t CountEntities()
        {
            const std::array required{ *GetRegistry()->GetId<T>() };
            std::size_t count = 0;
            for (const auto* archetype : QueryArchetypes(required))
            {
                for (std::size_t chunk = 0; chunk < archetype->GetChunkCount(); ++chunk)
                    count += archetype->GetChunk(chunk).GetEntityCount();
            }
            return count;
        }

        /// @brief Script終了処理を済ませ、登録を残したままWorldを空にする。
        static bool ClearSceneEntities(void* context, void (*clearScripts)(void*));


        /// @brief YAML入出力で参照する登録情報を借用する。ECS未初期化時はnullptr
        static const ComponentRegistry* GetRegistry() noexcept;

        /// @brief EntityのActive設定を変更し、変更した場合だけ通知する。
        /// @return 設定を受理した場合はtrue、操作できないEntityはfalse
        static bool SetActive(EntityHandle handle, bool active);

        /// @brief Static の付け外しを通知する。親子の不変条件の処理は TransformProcess::SetStatic が持つ
        static void NotifyStaticEntityChanged(EntityHandle handle);

        /// @brief Handleに対応するComponentを借用する。
        /// @param handle 対象EntityのHandle
        /// @return Componentへの非所有ポインタ。Entity無効またはComponent不在ではnullptr
        /// @note 構造変更でポインタは無効になるため、長期保持にはHandleを使う
        template<class T>
        static T* GetComponent(EntityHandle handle) noexcept
        {
            assert(s_instance);
            return s_instance->m_world.GetComponent<T>(handle);
        }

        /// @brief GetLiveEntitySlotで解決した行からComponentを借用する
        /// @note 同じEntityの複数の列とStaticかどうかを、Handleを1回だけ引いて読むときに使う
        template<class T>
        static T* GetComponent(const EntitySlot& slot) noexcept
        {
            assert(s_instance);
            return s_instance->m_world.GetComponent<T>(slot);
        }

        /// @brief GetLiveEntitySlotで解決した行のArchetypeがStaticTagを持てばtrue
        /// @note HasComponent<StaticTag>と同じ判定を、Handleを引き直さずに行う
        static bool IsStatic(const EntitySlot& slot) noexcept
        {
            assert(s_instance);
            return s_instance->m_world.IsStatic(slot);
        }

        /// @brief 生存中の Entity が指定 Component（0バイトの Tag を含む）を持てば true
        /// @note Tag は列を持たないため GetComponent では判定できない
        template<class T>
        static bool HasComponent(EntityHandle handle)
        {
            assert(s_instance);
            if constexpr (std::is_empty_v<T>)
                return s_instance->m_world.HasTag<T>(handle);
            else
                return s_instance->m_world.GetComponent<const T>(handle) != nullptr;
        }

        /// @brief 0バイトの Tag を追加する。Process 内では反映を予約する
        /// @note StaticTag の付け外しは親子の不変条件を保つ TransformProcess::SetStatic で行う。
        /// 直接使ってよいのは不変条件を満たすと保証できる経路（保存データの展開と Undo の復元）だけ
        template<class T>
        static bool AddComponent(EntityHandle handle)
        {
            static_assert(std::is_empty_v<T>, "Data Components are added through CreateEntity or AddProcess");
            assert(s_instance);
            return s_instance->m_world.AddTag<T>(handle);
        }

        /// @brief 0バイトの Tag を取り除く。Process 内では反映を予約する
        template<class T>
        static bool RemoveComponent(EntityHandle handle)
        {
            static_assert(std::is_empty_v<T>, "Data Components are removed through RemoveProcess");
            assert(s_instance);
            return s_instance->m_world.RemoveTag<T>(handle);
        }

        /// @brief EntityにProcess要求Componentを追加する。
        template<auto Function>
        static void AddProcess(EntityHandle handle)
        {
            assert(s_instance);
            s_instance->m_world.AddProcess(handle, ProcessKey<Function>);
        }

        /// @brief Entityから他Processに不要なProcess要求Componentを削除する。
        template<auto Function>
        static void RemoveProcess(EntityHandle handle)
        {
            assert(s_instance);
            s_instance->m_world.RemoveProcess(handle, ProcessKey<Function>);
        }

        /// @brief 指定phaseのProcessを実行する。
        /// @param phase 実行するProcessのphase
        static void Run(ECSProcessPhase phase)
        {
            assert(s_instance);
            s_instance->RunImpl(phase);
        }

        /// @brief 破棄予約済みEntityを実際に破棄する。
        static void EndFrame()
        {
            assert(s_instance);
            s_instance->EndFrameImpl();
        }

    private:
        // Run・EndFrameの実体。static窓口から呼ぶ
        void RunImpl(ECSProcessPhase phase);
        void EndFrameImpl();

        // 生の Entity は ECS の中だけで使う。外は IsLive・IsActive で確かめる
        static Entity* GetEntity(EntityHandle handle) noexcept;


        /// @brief Initialize中に標準ComponentとProcessを登録する
        void RegisterECS();

        template<class Process>
            requires requires(const ComponentRegistry& registry)
            {
                ECSProcessFunctionTraits<decltype(&Process::Run)>::BuildRequirements(registry);
            }
        bool RegisterProcess(ECSProcessPhase phase, std::string_view name, const ECSProcessParallel& parallel = {})
        {
            // 型付きの Run を既存の Chunk 単位の実行経路へ登録する
            if (!m_world.RegisterProcess<&Process::Run, typename ECSDetail::ProcessComponents<Process>::Type>(phase, name, parallel))
                return false;

            // 所属が空の内部 Process は、Entity へ追加しても意味がないため Add Process の一覧に出さない
            const ProcessHandle handle{ m_world.m_processes.size() - 1 };
            if (m_world.m_processes.back()->GetComponents().empty())
                return true;

            // 一覧には全構成で登録する。Inspector の構築関数だけは Editor 構成で渡す
            RegisteredProcess registered{ handle, name };
#if HESTIA_EDITOR
            if constexpr (requires { &Process::BuildInspector; })
                registered.buildInspector = &Process::BuildInspector;
#endif
            m_processes.push_back(registered);
            return true;
        }

        /// @brief 並列の登録設定を作る。BeginJobs・EndJobsは並列で登録するProcessが持つときだけ使う
        template<class Process>
        static ECSProcessParallel MakeParallel(std::uint32_t grain) noexcept
        {
            assert(grain > 0);
            ECSProcessParallel parallel{ grain };
            if constexpr (requires { &Process::BeginJobs; })
                parallel.beginJobs = &Process::BeginJobs;
            if constexpr (requires { &Process::EndJobs; })
                parallel.endJobs = &Process::EndJobs;
            return parallel;
        }

        template<class API, class Process>
        bool RegisterGameProcess(ECSProcessPhase phase, std::string_view name, const ECSProcessParallel& parallel = {})
        {
            auto& binding = m_processAPI.Get<API>();
            if (binding.process.IsValid() || !RegisterProcess<Process>(phase, name, parallel))
                return false;

            // ECS の登録が成功してから、追加・検索に使うインデックスを公開する
            binding.process = { m_world.m_processes.size() - 1 };
            return true;
        }

        ECSProcessInvoke ResolveProcess(ProcessHandle process) const noexcept;

        ComponentRegistry m_registry;
        ECSWorld m_world;
        ECSProcessAPI m_processAPI;
        std::vector<RegisteredProcess> m_processes;
        bool m_isInitializing = false;
        bool m_isInitialized = false;

        static ECSSystem* s_instance;
    };
}

#endif // _ECS_SYSTEM_H_
