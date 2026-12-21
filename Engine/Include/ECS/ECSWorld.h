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
#include <thread>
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
            EntityHandle entity;
            ECSProcessInvoke process = nullptr;             // AddProcess・RemoveProcessでのみ使用
            ChangeKind kind = ChangeKind::Create;
            std::vector<ComponentTypeId> componentTypes;    // Createでのみ使用
            ComponentTypeId tag = 0;                        // AddTag・RemoveTagでのみ使用
        };

        // 座標系Componentと共用Cacheの型ID。生成と構成変更で排他・必須を検証する
        struct SpatialComponentTypes
        {
            ComponentTypeId transform;
            ComponentTypeId uiTransform;
            ComponentTypeId cache;
        };

    public:
        explicit ECSWorld(const ComponentRegistry& registry);
        ~ECSWorld();

        ECSWorld(const ECSWorld&) = delete;
        ECSWorld& operator=(const ECSWorld&) = delete;

        /// @brief 必須Componentを接続し、Entity操作を利用可能にする。
        /// @param requiredTypes 登録済みでNameを含む必須Component。未初期化のときだけ呼ぶ
        void Initialize(std::span<const ComponentTypeId> requiredTypes);

        /// @brief Process参照、Chunk、Registry依存を順に解放する。
        void Finalize();

        /// @brief World初期化後、実行開始前にProcessを登録する。
        /// @param parallel grainを1以上にするとChunk単位で並列に実行する。既定は直列
        /// @note 同じFunctionはphaseに関係なく一度だけ登録でき、同phase内は登録順に実行する
        template<auto Function, class Components = void>
        bool RegisterProcess(ECSProcessPhase phase, std::string_view name = {},
            const ECSProcessParallel& parallel = {})
        {
            const ECSProcessInvoke key = ProcessKey<Function>;
            if (!CanRegisterProcess(key))
                return false;

            auto created = ECSProcess::Create<Function, Components>(*m_registry, phase, name, parallel);
            if (!created)
            {
                Logger::Error("ECS Process registration failed: invalid or duplicate Component requirements");
                return false;
            }

            auto process = std::make_unique<ECSProcess>(std::move(*created));
            return RegisterProcessImpl(key, std::move(process));
        }

        /// @brief 必須型を含む指定構成でEntityを生成する
        /// @param componentTypes 必須型を含むすべての登録済みComponent型ID
        /// @return 生成または予約したHandle。構成が無効な場合は無効Handle
        /// @note Process実行中は生成を保留し、反映まではGetEntityとGetComponentがnullptrを返す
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
            const EntitySlot* slot = m_isApplyingChanges ? nullptr : FindAliveSlot(handle);
            return slot != nullptr ? GetComponent<T>(*slot) : nullptr;
        }

        /// @brief 解決済みの行からComponentへの非所有ポインタを取得する。Handleを引き直さない
        /// @param slot FindAliveSlot・FindLiveSlotで得た、生存中のEntityの行
        /// @return Component不在・Tag・構造変更中はnullptr
        template<class T>
        T* GetComponent(const EntitySlot& slot) noexcept
        {
            using Component = std::remove_const_t<T>;
            const auto id = m_registry->GetId<Component>();
            if (m_isApplyingChanges || !id)
                return nullptr;

            const size_t column = slot.archetype->FindColumn(*id);
            if (column >= slot.archetype->GetLayout().components.size())
                return nullptr;

            return static_cast<T*>(slot.chunk->GetElement(column, slot.row));
        }

        /// @brief 解決済みの行のArchetypeがStaticTagを持てばtrue。構造変更中はfalse
        bool IsStatic(const EntitySlot& slot) const noexcept
        {
            return !m_isApplyingChanges && HasStaticTag(*slot.archetype);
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
        void EndFrame(void (*beforeDestroy)(std::span<const EntityHandle>) = nullptr);

        /// @brief 要求型をすべて含むArchetypeを構造変更まで借用する。
        std::vector<const Archetype*> QueryArchetypes(std::span<const ComponentTypeId> required) const;

        /// @brief 旧Scriptの終了後に、全Entity実体を空にして旧Handleを無効にする。
        bool ClearSceneEntities(void* context, void (*clearScripts)(void*));

    private:
        // 現在のECSSystemと、そのWorldを受け取ったWriterから呼び出す

        // 登録受付中か、同じ関数が未登録かを確認する
        bool CanRegisterProcess(ECSProcessInvoke key) const;
        // 既存Archetypeとの照合後にProcessを検索表へ登録する
        bool RegisterProcessImpl(ECSProcessInvoke key,
            std::unique_ptr<ECSProcess> process);

        // Initialize前にだけChunkのバイトサイズを変更する
        bool ConfigureChunkSize(size_t chunkByteSize) noexcept;
        bool ReserveSlot(EntityHandle& handle);     // 新しいHandleを予約してSlotを確保する
        void ReleaseSlot(uint32_t index) noexcept;  // Slotを解放してHandleを無効化する

        EntitySlot* FindAliveSlot(EntityHandle handle) noexcept;                // AliveのSlotを返す。破棄予約済みも実体解放までは取得可能
        const EntitySlot* FindAliveSlot(EntityHandle handle) const noexcept;    // 無効Handle・生成待ちはnullptr
        EntitySlot* FindLiveSlot(EntityHandle handle) noexcept;                 // FindAliveSlotから破棄予約済みも除く
        const EntitySlot* FindLiveSlot(EntityHandle handle) const noexcept;
        // Process実行・変更反映・フレーム終了のいずれかの最中で、構造変更を受け付けないか
        bool IsStructureLocked() const noexcept { return m_isRunningProcess || m_isApplyingChanges || m_isEndingFrame; }
        // Process実行中の構造変更の要求が、Runを呼んだスレッドから来ているか。並列のジョブからの要求を検出する
        bool IsOnProcessThread() const noexcept
        {
            return !m_isRunningProcess || std::this_thread::get_id() == m_processThread;
        }

        EntitySlot* FindSlot(EntityHandle handle) noexcept;                // 指定Handleに対応するSlotを返す。無効Handleはnullptr
        const EntitySlot* FindSlot(EntityHandle handle) const noexcept;    // 指定Handleに対応するSlotを返す。無効Handleはnullptr

        // 生存中EntityのName・Tag Componentの文字列を更新する
        bool SetName(EntityHandle handle, std::string_view name);
        bool SetTag(EntityHandle handle, std::string_view tag);
        // 破棄予約済みを除き、Nameが一致する最初のEntityを返す
        EntityHandle FindFirstEntityByName(std::string_view name) const noexcept;
        // 一致したHandleをm_searchResultsへ集め、次の検索まで貸し出す
        EntitySearchResult FindEntitiesByTag(std::string_view tag);
        EntitySearchResult FindEntitiesWithProcess(ECSProcessInvoke process);
        // Gameへ貸し出した検索結果を無効にする
        void ClearEntitySearchResults() noexcept { m_searchResults.clear(); }
        // 破棄予約列のindex番目をコピーで返す
        bool TryGetPendingDestroy(size_t index, EntityHandle& handle) const noexcept;

        Archetype* GetOrCreateArchetype(ArchetypeSignature signature);     // Component型IDの集合をキーにArchetypeを検索し、未登録なら新規作成する

        // Handleを予約し、Process実行中なら生成を保留、それ以外は即時に反映する
        EntityHandle RequestCreate(std::span<const ComponentTypeId> componentTypes);
        // 生成待ちSlotの構成からArchetypeを解決してEntityを構築する
        bool ApplyCreate(EntityHandle handle, std::vector<ComponentTypeId> componentTypes);
        // Chunkへ行を構築し、全列の成功後にSlotをAliveとして公開する
        bool ConstructEntity(EntityHandle handle, EntitySlot& slot, Archetype& archetype);

        // 構造変更要求を反映し、生成時はComponent型ID列の所有権を引き取る
        bool ApplyChange(ChangeRequest request);

        // 破棄予約済みを除く生存中Entityの署名にTagが含まれるか
        bool HasTag(EntityHandle handle, ComponentTypeId tag) const;
        // 構造変更中でも使えるよう、Archetypeの署名から直接StaticTagを調べる
        bool HasStaticTag(const Archetype& archetype) const;
        // Tag変更を検証し、Process実行中は予約、それ以外は即時に反映する
        bool ChangeTag(EntityHandle handle, ComponentTypeId tag, ChangeKind kind);
        // Tagを加減した署名のArchetypeへEntityを移す
        bool ApplyTagChange(EntitySlot& slot, ComponentTypeId tag, bool add);

        // ApplyChangeのComponent追加・削除処理
        void ApplyComponentChange(
            EntitySlot& slot,
            ECSProcess& process,
            bool add);

        // 必須型・座標系・共用Cacheなど、生成から破棄まで外せない型か
        bool IsPermanentComponent(ComponentTypeId type) const;
        // Process固有で、他の一致Processとも共有しない取り外し可能な型を返す
        std::vector<ComponentTypeId> GetRemovableProcessComponents(const Archetype& archetype,
            const ECSProcess& process) const;

        bool RemoveComponents(EntityHandle entity, std::span<const ComponentTypeId> types);
        bool RestoreComponents(EntityHandle entity, std::span<const ComponentSnapshot> snapshots);
        // 共通列を移し、不足列を既定構築または履歴から復元して移行先へ移す
        bool MoveEntity(EntitySlot& slot, Archetype& destination, std::span<const ComponentSnapshot> snapshots = {});
        // 末尾行で穴を埋めて行を詰め、移動したEntityのSlotを更新する
        void RemoveRow(Archetype& archetype, Chunk& chunk, size_t row) noexcept;
        // 保留中の構造変更を、生成取消を先に確定してから順に反映する
        void FlushChanges();
        // 破棄予約済みEntityの実体を解放し、Slotを返却する
        void FlushDestroy();
        // Process実行中の構造変更要求をqueueへ積む
        void AppendChange(ChangeRequest request);

        const ComponentRegistry* m_registry = nullptr;  // 非所有。Worldより長く存続する
#if HESTIA_PROFILER_ENABLED
        // 当フレームのECS統計をProfilerへ提出する
        void SubmitProfileStats() const;

        // 以下3つは当フレーム内の件数。EndFrameで提出後にリセットする
        std::size_t m_profileCreatedCount = 0;
        std::size_t m_profileDestroyedCount = 0;
        std::size_t m_profileMoveCount = 0;
#endif
        size_t m_chunkByteSize = 16 * 1024;                 // Initialize前にだけConfigureChunkSizeで変更できる
        std::optional<ComponentTypeId> m_nameType;          // Initializeで解決し、生成時の既定Name設定に使う
        std::optional<ComponentTypeId> m_staticTagType;     // 未登録ならStatic判定を常にfalseにする

        std::vector<ComponentTypeId> m_requiredTypes;           // 二分探索用にID昇順で保持する
        std::optional<SpatialComponentTypes> m_spatialTypes;    // ECSSystemがInitialize前に設定する。未設定なら座標系を検証しない

        std::vector<EntitySlot> m_entitySlots;  // EntitySlot
        std::vector<uint32_t> m_freeIndices;    // 空きSlotのindex

        // Component型IDの正規化済み集合をキーにArchetypeを所有する
        std::map<std::vector<ComponentTypeId>, std::unique_ptr<Archetype>> m_archetypes;

        std::vector<std::unique_ptr<ECSProcess>> m_processes;// Processの所有
        std::unordered_map<ECSProcessInvoke, size_t> m_processIndices;  // Process共通入口からm_processesのindexを検索する

        std::vector<ChangeRequest> m_pendingChanges;    // 保留中の構造変更Request
        std::vector<EntityHandle> m_pendingDestroy;     // 保留中の破棄予約済みEntity
        std::vector<EntityHandle> m_searchResults;      // Game に一時貸し出しする検索結果

        void* m_staticEntityChangedContext = nullptr;   // 非所有。通知先が寿命を管理する
        void (*m_staticEntityChanged)(void*, EntityHandle) = nullptr;
        void* m_entityActiveChangedContext = nullptr;   // 非所有。ECSSystemが設定する
        void (*m_entityActiveChanged)(void*, EntityHandle, bool) = nullptr;

        bool m_isInitialized = false;
        bool m_acceptsProcessRegistration = false;  // 最初のEntity生成・Run・EndFrameで閉じる
        bool m_isRunningProcess = false;            // trueの間は構造変更をm_pendingChangesへ保留する
        bool m_isApplyingChanges = false;           // trueの間はGetEntity・GetComponentがnullptrを返す
        bool m_isEndingFrame = false;               // trueの間は生成・破棄・構成変更を拒否する
        std::thread::id m_processThread;            // Runを呼んだスレッド。m_isRunningProcessの間だけ意味を持つ
    };
}

#endif // _ECS_WORLD_H_
