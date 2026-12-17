/*=============================================================================

 File   : ECSWorld.h
 Desc   : Entity、Archetype、Processと構造変更を調停する。

------------------------------------------------------------------------------

 Date   : 2026/10/16
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _ECS_WORLD_H_
#define _ECS_WORLD_H_

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

#include "API/EntityAPI.h"
#include "ECS/Archetype.h"
#include "ECS/ECSProcess.h"
#include "ECS/ECSProcessExecution.h"

namespace Hestia
{
    class ECSSystem;

    /// @brief 一つのComponentRegistryに属し、Entity・Archetype・Processを所有するECS World。
    /// @note Registryは非所有参照のため、Worldより長く存続する
    class ECSWorld
    {
        friend class ECSSystem;

        // 構造変更要求の種類
        enum class ChangeKind
        {
            Create,
            AddProcess,
            RemoveProcess,
            CancelCreate,
            AddTag,
            RemoveTag,
        };

        // 構造変更要求の内容
        struct ChangeRequest
        {
            EntityHandle m_entity;
            ECSProcessInvoke m_process = nullptr;
            ChangeKind m_kind = ChangeKind::Create;
            std::vector<ComponentTypeId> m_componentTypes;
            ComponentTypeId m_tag = 0;
        };

        struct SpatialComponentTypes
        {
            ComponentTypeId m_transform;
            ComponentTypeId m_uiTransform;
            ComponentTypeId m_cache;
        };

    public:
        explicit ECSWorld(const ComponentRegistry& registry,size_t chunkByteSize = 16 * 1024);
        ~ECSWorld();

        ECSWorld(const ECSWorld&) = delete;
        ECSWorld& operator=(const ECSWorld&) = delete;

        /// @brief 必須Componentを接続し、Entity操作を利用可能にする。
        bool Initialize(std::span<const ComponentTypeId> requiredTypes);

        /// @brief Process参照、Chunk、Registry依存を順に解放する。
        void Finalize();

        /// @brief World初期化後、実行開始前にProcessを登録する。
        /// @note 同じFunctionはphaseに関係なく一度だけ登録でき、同phase内は登録順に実行する
        template<auto Function, class Components = void>
        bool RegisterProcess(ECSProcessPhase phase, std::string_view name = {})
        {
            const ECSProcessInvoke key = ProcessKey<Function>;
            if (!CanRegisterProcess(key))
                return false;

            try
            {
                auto created = ECSProcess::Create<Function, Components>(*m_registry, phase, name);
                if (!created)
                {
                    Logger::Error("ECS Process registration failed: invalid or duplicate Component requirements");
                    return false;
                }

                auto process = std::make_unique<ECSProcess>(std::move(*created));
                return RegisterProcessImpl(key, std::move(process));
            }
            catch (...)
            {
                Logger::Error("ECS Process registration failed");
                return false;
            }
        }

        /// @brief 新しいHandleを予約してEntityを作成する。
        /// @note Process実行中は生成を保留し、反映まではGetEntityとGetComponentがnullptrを返す
        /// @return 成功時はEntityHandle、失敗時は無効Handle
        EntityHandle CreateEntity();

        /// @brief 必須型を含む指定構成でEntityを生成する
        /// @param componentTypes 必須型を含むすべての登録済みComponent型ID
        /// @return 生成または予約したHandle。構成が無効な場合は無効Handle
        EntityHandle CreateEntity(std::span<const ComponentTypeId> componentTypes);

        /// @brief Entityを生成取消、または破棄予約する。
        /// @param handle 対象EntityのHandle
        /// @param additional 同時に予約する生存中のHandle。対象自身と重複を含めない
        /// @note 生成待ちは取消し、生存中の対象は破棄予約してEndFrameまで実体を保持する
        void DestroyEntity(EntityHandle handle, std::span<const EntityHandle> additional = {});

        /// @brief Handleの現在位置からEntityを取得する。
        /// @param handle 対象EntityのHandle
        /// @return 生存中Entityへの非所有ポインタ。無効Handle・生成待ち・構造変更中はnullptr
        /// @note 返すポインタは構造変更で無効になるため、長期保持にはHandleを使う
        Entity* GetEntity(EntityHandle handle) noexcept;
        const Entity* GetEntity(EntityHandle handle) const noexcept;

        /// @brief 生存中のEntityのActive設定を更新し、設定が変わった場合は通知する。
        /// @return 設定を受理した場合はtrue、生成待ち・破棄予約済み・無効Handleはfalse
        bool SetActive(EntityHandle handle, bool active);

        /// @brief Static の変更を通知する。空の Handle は World 全消去を表す
        /// @note 構造変更中にも呼ぶため、通知先は Handle の記録のみ行う
        void SetStaticEntityChangedCallback(void* context, void (*callback)(void*, EntityHandle)) noexcept;
        /// @brief World 行列の確定時、Static の場合だけ変更を通知する
        void NotifyStaticEntityChanged(EntityHandle handle) const;

        /// @brief Componentへの非所有ポインタを取得する。
        /// @param handle 対象EntityのHandle
        /// @return Componentへの非所有ポインタ。無効Handle・生成待ち・Component不在・Tag・構造変更中はnullptr
        /// @note 返すポインタは構造変更で無効になるため、長期保持にはHandleを使う
        template<class T>
        T* GetComponent(EntityHandle handle) noexcept
        {
            if (m_isApplyingChanges)
                return nullptr;

            using Component = std::remove_const_t<T>;
            const auto id = m_registry->GetId<Component>();
            EntitySlot* slot = FindAliveSlot(handle);
            if (!id || slot == nullptr)
                return nullptr;

            const size_t column = slot->m_archetype->FindColumn(*id);
            if (column >= slot->m_archetype->GetLayout().m_components.size())
                return nullptr;

            return static_cast<T*>(slot->m_chunk->GetElement(column, slot->m_row));
        }

        /// @brief 生存中のEntityの署名にTagが含まれていればtrue
        /// @note Process内で予約した変更は反映後に見える
        template<class T>
        bool HasTag(EntityHandle handle) const
        {
            static_assert(std::is_empty_v<T>);
            const auto id = m_registry->GetId<T>();
            return id && HasTag(handle, *id);
        }

        /// @brief Entityの署名にTagを追加する。Process内では反映を予約する
        /// @return 成功または予約済み: true / 無効な対象またはTag: false
        template<class T>
        bool AddTag(EntityHandle handle)
        {
            static_assert(std::is_empty_v<T>);
            const auto id = m_registry->GetId<T>();
            return id && ChangeTag(handle, *id, ChangeKind::AddTag);
        }

        /// @brief Entityの署名からTagを取り除く。Process内では反映を予約する
        /// @return 成功または予約済み: true / 無効な対象またはTag: false
        template<class T>
        bool RemoveTag(EntityHandle handle)
        {
            static_assert(std::is_empty_v<T>);
            const auto id = m_registry->GetId<T>();
            return id && ChangeTag(handle, *id, ChangeKind::RemoveTag);
        }

        /// @brief Processの所属Component構成を追加する。
        /// @param handle 対象EntityのHandle
        /// @param process 登録済みProcessの共通入口
        /// @note 既存値を維持し、Process実行中は現在のProcess完了後に反映する
        /// @return 要求を受理した場合はtrue
        bool AddProcess(EntityHandle handle, ECSProcessInvoke process);

        /// @brief Process固有Componentを構成から除く。
        /// @param handle 対象EntityのHandle
        /// @param process 登録済みProcessの共通入口
        /// @note 他の一致Processと必須Componentが要求する型は残す
        void RemoveProcess(EntityHandle handle, ECSProcessInvoke process);

        /// @brief 指定phaseのProcessを登録順に実行する。
        /// @param phase 実行するProcess phase
        /// @note Process中の構造変更要求は、そのProcessの全Chunk実行後に反映する
        /// Processが例外を送出した場合は記録後にRunを中断する
        void Run(ECSProcessPhase phase);

        /// @brief 破棄予約済みEntityを実際に削除する。
        /// @param beforeDestroy 構造変更の適用後、予約済みの行を解放する前に呼ぶ処理
        void EndFrame(void (*beforeDestroy)(ECSWorld&, std::span<const EntityHandle>) = nullptr);

        /// @brief 要求型をすべて含むArchetypeを構造変更まで借用する。
        std::vector<const Archetype*> QueryArchetypes(std::span<const ComponentTypeId> required) const;

        /// @brief 旧Scriptの終了後に、全Entity実体を空にして旧Handleを無効にする。
        bool ClearSceneEntities(void* context, void (*clearScripts)(void*));

    private:
        // 現在のECSSystemと、そのWorldを受け取ったWriterから呼び出す
        std::optional<SerializedEntity> SerializeEntity(EntityHandle handle) const;


        bool CanRegisterProcess(ECSProcessInvoke key) const;
        bool RegisterProcessImpl(ECSProcessInvoke key,
            std::unique_ptr<ECSProcess> process);

        bool ConfigureChunkSize(size_t chunkByteSize) noexcept;
        bool ReserveSlot(EntityHandle& handle);     // 新しいHandleを予約してSlotを確保する
        void ReleaseSlot(uint32_t index) noexcept;  // Slotを解放してHandleを無効化する

        EntitySlot* FindAliveSlot(EntityHandle handle) noexcept;                // AliveのSlotを返す。破棄予約済みも実体解放までは取得可能
        const EntitySlot* FindAliveSlot(EntityHandle handle) const noexcept;    // 無効Handle・生成待ちはnullptr

        EntitySlot* FindSlot(EntityHandle handle) noexcept;                // 指定Handleに対応するSlotを返す。無効Handleはnullptr
        const EntitySlot* FindSlot(EntityHandle handle) const noexcept;    // 指定Handleに対応するSlotを返す。無効Handleはnullptr

        bool SetName(EntityHandle handle, std::string_view name);
        bool SetTag(EntityHandle handle, std::string_view tag);
        EntityHandle FindFirstEntityByName(std::string_view name) const noexcept;
        EntitySearchResult FindEntitiesByTag(std::string_view tag);
        EntitySearchResult FindEntitiesWithProcess(ECSProcessInvoke process);
        void ClearEntitySearchResults() noexcept { m_searchResults.clear(); }
        bool TryGetPendingDestroy(size_t index, EntityHandle& handle) const noexcept;

        Archetype* GetOrCreateArchetype(ArchetypeSignature signature);     // Component型IDの集合をキーにArchetypeを検索し、未登録なら新規作成する

        EntityHandle RequestCreate(std::span<const ComponentTypeId> componentTypes);
        bool ApplyCreate(EntityHandle handle, std::vector<ComponentTypeId> componentTypes);
        bool ConstructEntity(EntityHandle handle, EntitySlot& slot, Archetype& archetype);

        // 構造変更要求を反映し、生成時はComponent型ID列の所有権を引き取る
        bool ApplyChange(ChangeRequest request);

        bool HasTag(EntityHandle handle, ComponentTypeId tag) const;
        bool HasStaticTag(const Archetype& archetype) const;
        bool ChangeTag(EntityHandle handle, ComponentTypeId tag, ChangeKind kind);
        bool ApplyTagChange(EntitySlot& slot, ComponentTypeId tag, bool add);

        // ApplyChangeのComponent追加・削除処理
        void ApplyComponentChange(
            EntitySlot& slot,
            ECSProcess& process,
            bool add);

        bool IsPermanentComponent(ComponentTypeId type) const;
        std::vector<ComponentTypeId> GetRemovableProcessComponents(const Archetype& archetype,
            const ECSProcess& process) const;

#if HESTIA_EDITOR || HESTIA_TEST
        bool RemoveEditorComponents(EntityHandle entity, std::span<const ComponentTypeId> types);
        bool RestoreEditorComponents(EntityHandle entity, std::span<const ComponentSnapshot> snapshots);
#endif
        bool MoveEntity(EntitySlot& slot, Archetype& destination, std::span<const ComponentSnapshot> snapshots = {});
        void RemoveRow(Archetype& archetype, Chunk& chunk, size_t row) noexcept;
        void FlushChanges();
        void FlushDestroy();
        void AppendChange(ChangeRequest request);

        const ComponentRegistry* m_registry = nullptr;
#if HESTIA_PROFILER_ENABLED
        void SubmitProfileStats() const;

        std::size_t m_profileCreatedCount = 0;
        std::size_t m_profileDestroyedCount = 0;
        std::size_t m_profileMoveCount = 0;
#endif
        size_t m_chunkByteSize = 16 * 1024;
        std::optional<ComponentTypeId> m_nameType;
        std::optional<ComponentTypeId> m_staticTagType;

        std::vector<ComponentTypeId> m_requiredTypes;
        std::optional<SpatialComponentTypes> m_spatialTypes;

        std::vector<EntitySlot> m_entitySlots;  // EntitySlot
        std::vector<uint32_t> m_freeIndices;    // 空きSlotのindex

        // Component型IDの正規化済み集合をキーにArchetypeを所有する
        std::map<std::vector<ComponentTypeId>, std::unique_ptr<Archetype>> m_archetypes;

        std::vector<std::unique_ptr<ECSProcess>> m_processes;// Processの所有
        std::unordered_map<ECSProcessInvoke, size_t> m_processIndices;  // Process共通入口からm_processesのindexを検索する

        std::vector<ChangeRequest> m_pendingChanges;    // 保留中の構造変更Request
        std::vector<EntityHandle> m_pendingDestroy;     // 保留中の破棄予約済みEntity
        std::vector<EntityHandle> m_searchResults;      // Game に一時貸し出しする検索結果

        void* m_staticEntityChangedContext = nullptr;
        void (*m_staticEntityChanged)(void*, EntityHandle) = nullptr;
        void* m_entityActiveChangedContext = nullptr;
        void (*m_entityActiveChanged)(void*, EntityHandle, bool) = nullptr;

        bool m_isInitialized = false;
        bool m_acceptsProcessRegistration = false;
        bool m_isRunningProcess = false;
        bool m_isApplyingChanges = false;
        bool m_isEndingFrame = false;
    };
}

#endif // _ECS_WORLD_H_
