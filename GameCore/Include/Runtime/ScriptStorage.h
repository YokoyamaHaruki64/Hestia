/*=============================================================================

 File   : ScriptStorage.h
 Desc   : 型ごとの Script 配列とコールバック実行を管理する。

------------------------------------------------------------------------------

 Date   : 2026/11/13
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _SCRIPT_STORAGE_H_
#define _SCRIPT_STORAGE_H_

#include <cstddef>
#include <cstdint>
#include <list>
#include <memory>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

#include "Engine/Include/API/GameEngineAPI.h"
#include "Engine/Include/API/EntityHandle.h"
#include "GameCore/Include/API/GameLogger.h"
#include "ScriptRef.h"
#include "SerializeController.h"

namespace HestiaGame::Detail
{
    using AttachedScriptIndices =
        std::unordered_map<Hestia::EntityHandle, std::vector<std::size_t>, Hestia::EntityHandleHash>;

    enum class ScriptPhase
    {
        FixedUpdate,
        Update,
        LateUpdate
    };

    /// @brief STLはtemplateで渡せない(vector<ScriptStorage<T>>は不可)ため、型消去としてインターフェースを定義する
    /// @note GameRuntimeはIScriptStorageのポインタを保持し、ポリモーフィズムで型ごとのScriptStorageを操作する
    class IScriptStorage
    {
    public:
        IScriptStorage(std::string_view className, SerializeController::Reader read,
            SerializeController::ReadAllFields readAll, SerializeController::Writer write)
            : m_className(className), m_read(read), m_readAll(readAll), m_write(write) {}

        virtual ~IScriptStorage() = default;
        /// @brief Scriptのコールバックを呼ぶ
        /// @param phase コールバックの種類
        /// @note 更新対象の Dense 配列を走査する
        virtual void Run(ScriptPhase phase) = 0;

        /// @brief Entity の Active 設定を受け取り、Script の有効状態の変化を通知する
        /// @param entity 対象
        /// @param active 状態
        /// @param lastAttachment Entityが最後にアタッチされたScriptのAttachment番号。これより大きいAttachment番号のScriptはまだアタッチされていないため、通知しない。
        virtual void NotifyActive(Hestia::EntityHandle entity, bool active, std::size_t lastAttachment) = 0;

        /// @brief Entityを削除する
        /// @param entity 対象
        /// @return 成功/失敗
        virtual bool Remove(Hestia::EntityHandle entity) = 0;

        /// @brief 全削除
        virtual void DestroyAll() = 0;

        /// @brief Script実体の生成/削除をバッチ処理
        /// @note 初期配置の完了時とフレーム末尾に呼ぶ
        virtual bool Flush(AttachedScriptIndices& attachments, std::size_t storageIndex) = 0;

        /// @brief 既定状態のScriptを生成して追加を予約する。
        virtual bool AddDefault(Hestia::EntityHandle entity, std::size_t attachment) = 0;

        /// @brief Scene Script の追加と値の反映が完了した後に開始を通知する。
        virtual void StartSceneScripts() = 0;

        /// @brief 確定済みまたは追加予約中の Script を借用する。
        virtual void* FindInstance(Hestia::EntityHandle entity) noexcept = 0;

        /// @brief 保存時の基準になる型の既定値を取得する。
        virtual std::vector<Hestia::ScriptFieldValue> ReadDefaultFields() const = 0;

        std::string_view GetClassName() const noexcept { return m_className; }

        std::optional<Hestia::ScriptFieldValue> ReadField(const void* instance, std::string_view name) const
        {
            return m_read && instance ? m_read(instance, name) : std::nullopt;
        }

        std::vector<Hestia::ScriptFieldValue> ReadFields(const void* instance) const
        {
            return m_readAll(instance);
        }

        bool WriteField(void* instance, std::string_view name, const Hestia::SerializedValue& value) const
        {
            return m_write && instance && m_write(instance, name, value);
        }

        bool HasFields() const noexcept { return m_readAll != nullptr; }

    private:
        std::string_view m_className;
        SerializeController::Reader m_read;
        SerializeController::ReadAllFields m_readAll;
        SerializeController::Writer m_write;
    };

    template<class T>
    struct ScriptState
    {
        ScriptState(Hestia::EntityHandle entity, T* script, std::size_t attachment)
            : entity(entity), reference(new ScriptReference<T>{ script }), attachment(attachment)
        {
        }

        // noexcept コピー
        ScriptState(ScriptState&& other) noexcept
            : entity(other.entity), reference(std::exchange(other.reference, nullptr)),
              attachment(other.attachment), enabled(other.enabled),
              entityActive(other.entityActive), started(other.started), removed(other.removed)
        {
        }

        // noexcept ムーブ
        ScriptState& operator=(ScriptState&& other) noexcept
        {
            std::swap(reference, other.reference);
            entity = other.entity;
            attachment = other.attachment;
            enabled = other.enabled;
            entityActive = other.entityActive;
            started = other.started;
            removed = other.removed;
            return *this;
        }

        ~ScriptState()
        {
            if (reference != nullptr)
                reference->Release();
        }

        Hestia::EntityHandle entity;
        ScriptReference<T>* reference;
        std::size_t attachment;
        bool enabled = true;
        bool entityActive = false;
        bool started = false;
        bool removed = false;
    };

    /// @brief ScriptStorageの具体型
    /// @tparam T Scriptの型
    /// @details 固定容量ページにScript本体とScriptStateの配列を保持する。
    /// EntityHandleのindexから位置を引くSparse配列と、追加・削除待ちの要求も保持する。
    template<class T>
    class ScriptStorage final : public IScriptStorage
    {
        static_assert(std::is_copy_constructible_v<T> || std::is_nothrow_move_constructible_v<T>,
            "Script must be copy constructible or nothrow move constructible to commit a pending addition");
        static_assert(std::is_move_assignable_v<T> || std::is_copy_assignable_v<T>,
            "Script must be move or copy assignable for Swap Remove");

    public:
        ScriptStorage(const Hestia::GameEngineAPI& engineAPI, std::string_view className,
            SerializeController::Reader read, SerializeController::ReadAllFields readAll,
            SerializeController::Writer write)
            : IScriptStorage(className, read, readAll, write), m_engineAPI(engineAPI) {}

        // @brief Scriptを追加する
        template<class... Args>
        ScriptRef<T> Add(Hestia::EntityHandle entity, std::size_t attachment, bool start, Args&&... args)
        {
            if (Find(entity) != nullptr)
                return {};

            // 追加通知の中で別の Script を追加しても、コールバック中の実体を移動しない
            auto& pending = m_pending.emplace_back(entity, attachment, std::forward<Args>(args)...);
            ScriptRef<T> reference(pending.state.reference);
            pending.state.entityActive = m_engineAPI.entity->IsActive(entity);
            if (start)
                Start(pending.state);

            return reference;
        }

        ScriptRef<T> Get(Hestia::EntityHandle entity) noexcept
        {
            auto* state = Find(entity);
            return state != nullptr ? ScriptRef<T>(state->reference) : ScriptRef<T>{};
        }

        bool SetEnabled(Hestia::EntityHandle entity, bool enabled)
        {
            auto* state = Find(entity);
            if (state == nullptr)
                return false;
            if (state->enabled == enabled)
                return true;

            state->enabled = enabled;
            if (state->started && state->entityActive)
                NotifyEnabled(*state, enabled);
            return true;
        }

        std::vector<Hestia::EntityHandle> FindEntities() const
        {
            std::vector<Hestia::EntityHandle> entities;
            for (const auto& page : m_pages)
            {
                for (const auto& state : page->states)
                {
                    if (!state.removed && m_engineAPI.entity->Exists(state.entity))
                        entities.push_back(state.entity);
                }
            }
            for (const auto& pending : m_pending)
            {
                const auto& state = pending.state;
                if (!state.removed && m_engineAPI.entity->Exists(state.entity))
                    entities.push_back(state.entity);
            }
            return entities;
        }

        void Run(ScriptPhase phase) override
        {
            /*
            * requires(T& script, Hestia::EntityHandle self){ script.FixedUpdate(self); } の返り値はbool
            * T型のscriptがselfを引数に取るメンバ関数を持つかどうかを判定することができる
            */


            switch (phase)
            {
            case ScriptPhase::FixedUpdate:
                if constexpr (requires(T & script, Hestia::EntityHandle self) { script.FixedUpdate(self); })
                    RunPhase([](T& script, Hestia::EntityHandle self) { script.FixedUpdate(self); });
                break;
            case ScriptPhase::Update:
                if constexpr (requires(T & script, Hestia::EntityHandle self) { script.Update(self); })
                    RunPhase([](T& script, Hestia::EntityHandle self) { script.Update(self); });
                break;
            case ScriptPhase::LateUpdate:
                if constexpr (requires(T & script, Hestia::EntityHandle self) { script.LateUpdate(self); })
                    RunPhase([](T& script, Hestia::EntityHandle self) { script.LateUpdate(self); });
                break;
            }
        }

        void NotifyActive(Hestia::EntityHandle entity, bool active, std::size_t lastAttachment) override
        {
            auto* state = Find(entity);
            if (state == nullptr || state->attachment > lastAttachment || state->entityActive == active)
                return;

            // コールバックから enabled を切り替える場合も、受け取った Active 設定を使う
            state->entityActive = active;
            if (state->started && state->enabled)
                NotifyEnabled(*state, active);
        }

        bool Remove(Hestia::EntityHandle entity) override
        {
            const auto index = FindDenseIndex(entity);
            if (index != INVALID_INDEX)
            {
                auto& state = GetPage(index).states[index % PAGE_CAPACITY];
                if (!state.removed)
                {
                    // Handle を削除待ち配列へ入れ、反映時点の DenseIndex を解決する
                    m_pendingRemovals.push_back(entity);
                    NotifyDestroy(state);
                    return true;
                }
            }

            for (auto& pending : m_pending)
            {
                if (pending.state.entity == entity && !pending.state.removed)
                {
                    NotifyDestroy(pending.state);
                    return true;
                }
            }
            return false;
        }

        void DestroyAll() override
        {
            for (const auto& page : m_pages)
                for (auto& state : page->states)
                    NotifyDestroy(state);
            for (auto& pending : m_pending)
                NotifyDestroy(pending.state);

            // 型のStorageを残し、旧Sceneの実体と位置情報だけを解放する
            m_pages.clear();
            m_denseCount = 0;
            m_sparse.clear();
            m_pending.clear();
            m_pendingRemovals.clear();
        }

        bool AddDefault(Hestia::EntityHandle entity, std::size_t attachment) override
        {
            if constexpr (std::is_default_constructible_v<T>)
                return static_cast<bool>(Add(entity, attachment, false));

            return false;
        }

        void StartSceneScripts() override
        {
            for (const auto& page : m_pages)
            {
                for (auto& state : page->states)
                    Start(state);
            }
        }

        void* FindInstance(Hestia::EntityHandle entity) noexcept override
        {
            const auto* state = Find(entity);
            return state ? state->reference->script : nullptr;
        }

        std::vector<Hestia::ScriptFieldValue> ReadDefaultFields() const override
        {
            if constexpr (std::is_default_constructible_v<T>)
            {
                const T defaults{};
                return ReadFields(&defaults);
            }
            return {};
        }

        /// @brief Script実体の削除と追加を反映する
        bool Flush(AttachedScriptIndices& attachments, std::size_t storageIndex) override
        {
            // 再追加に備え、古いインスタンスを先に外す
            while (!m_pendingRemovals.empty())
            {
                const auto entity = m_pendingRemovals.back();
                SwapRemove(FindDenseIndex(entity));
                m_pendingRemovals.pop_back();

                auto entry = attachments.find(entity);
                std::erase(entry->second, storageIndex);
                if (entry->second.empty())
                    attachments.erase(entry);
            }

            while (!m_pending.empty())
            {
                auto& pending = m_pending.front();
                if (!pending.state.removed)
                {
                    const auto index = m_denseCount;
                    const auto entity = pending.state.entity;
                    std::vector<std::size_t>* attached = nullptr;
                    try
                    {
                        // 実体の反映後に逆引きの確保が失敗しないよう、先に空きを確保する
                        ReserveFor(entity);
                        attached = &attachments[entity];
                        attached->reserve(attached->size() + 1);
                        GetPage(index).scripts.emplace_back(
                            std::move_if_noexcept(pending.script));    // ムーブが例外を投げ得る場合はコピーを使う(move_if_noexceptの機能)
                    }
                    catch (...)
                    {
                        if (attached && attached->empty())
                            attachments.erase(entity);
                        Logger::Error("ScriptStorage failed to place a Script in dense storage");
                        return false;
                    }

                    // Stateの設定とSparseの更新はScriptの配置に成功してから行う
                    auto& page = GetPage(index);
                    auto& state = page.states.emplace_back(std::move(pending.state));
                    state.reference->script = &page.scripts.back();       // ScriptRefの参照先を更新
                    m_sparse[state.entity.index] = { state.entity.generation, index };
                    attached->push_back(storageIndex);
                    ++m_denseCount;
                }
                m_pending.pop_front();
            }
            return true;
        }

    private:
        void Start(ScriptState<T>& state)
        {
            if (state.started || state.removed)
                return;

            // OnEnable 中の状態変更や削除にも、開始済みの実体として応答する
            state.started = true;
            if (state.entityActive && state.enabled)
                NotifyEnabled(state, true);

            const auto entity = state.entity;
            if constexpr (requires(T& script) { script.OnStart(entity); })
            {
                if (!state.removed)
                    Invoke([&] { state.reference->script->OnStart(entity); });
            }
        }

        void NotifyEnabled(ScriptState<T>& state, bool enabled)
        {
            T& script = *state.reference->script;
            const auto self = state.entity;
            if (enabled)
            {
                if constexpr (requires { script.OnEnable(self); })
                    Invoke([&] { script.OnEnable(self); });
            }
            else
            {
                if constexpr (requires { script.OnDisable(self); })
                    Invoke([&] { script.OnDisable(self); });
            }
        }

        // Script配列系統の無効index
        static constexpr std::size_t INVALID_INDEX = static_cast<std::size_t>(-1);
        static constexpr std::size_t PAGE_CAPACITY = 128;

        // 固定容量ページ
        struct Page
        {
            Page()
            {
                scripts.reserve(PAGE_CAPACITY);
                states.reserve(PAGE_CAPACITY);
            }

            std::vector<T> scripts;
            std::vector<ScriptState<T>> states;
        };

        Page& GetPage(std::size_t index) noexcept
        {
            return *m_pages[index / PAGE_CAPACITY];
        }

        // Sparse配列の要素
        struct SparseEntry
        {
            std::uint32_t generation = 0;
            std::size_t denseIndex = INVALID_INDEX;
        };

        // Scriptの追加待ちの要素
        struct PendingAdd
        {
            template<class... Args>
            PendingAdd(Hestia::EntityHandle entity, std::size_t attachment, Args&&... args)
                : script(std::forward<Args>(args)...),
                  state{ entity, &script, attachment }
            {
            }

            T script;
            ScriptState<T> state;
        };

        // 関数呼出の本体
        template<class Function>
        void Invoke(Function&& function)
        {
            try
            {
                function();
            }
            catch (...)
            {
                Logger::Error("Script callback threw an exception");
            }
        }

        // Scriptを走査し、条件を満たすもののコールバックを呼び出す
        // Tによって関数シグネチャが変わるため、関数をCallbackとしてTemplate化する
        // ここで想定するCallbackのシグネチャはvoid(T&, Hestia::EntityHandle)で、
        // Callback内の想定する実装はScriptの対応するメンバ関数を呼ぶことを想定している
        template<class Callback>
        void RunPhase(Callback callback)
        {
            const auto pageCount = (m_denseCount + PAGE_CAPACITY - 1) / PAGE_CAPACITY;
            for (std::size_t pageIndex = 0; pageIndex < pageCount; ++pageIndex)
            {
                auto& page = *m_pages[pageIndex];
                for (std::size_t index = 0; index < page.states.size(); ++index)
                {
                    auto& state = page.states[index];
                    const auto self = state.entity;

                    // ScriptStateの状態を確認し、コールバックを呼び出す
                    if (state.removed || !state.started ||
                        !state.enabled ||
                        !m_engineAPI.entity->IsActive(self))  // API経由なのでアクセスコスト大。最適化の候補に
                        continue;

                    T& script = page.scripts[index];

                    Invoke([&] { callback(script, self); });
                }
            }
        }

        void NotifyDestroy(ScriptState<T>& state)
        {
            if (state.removed)
                return;

            // 削除フラグを立て、OnDestroyを呼ぶ
            T& script = *state.reference->script;
            state.removed = true;
            state.reference->script = nullptr;
            if constexpr (requires { script.OnDestroy(state.entity); })
            {
                if (state.started)
                    Invoke([&] { script.OnDestroy(state.entity); });
            }
        }

        ScriptState<T>* Find(Hestia::EntityHandle entity) noexcept
        {
            const auto index = FindDenseIndex(entity);

            if (index != INVALID_INDEX)
            {
                auto& state = GetPage(index).states[index % PAGE_CAPACITY];
                if (!state.removed)
                    return &state;
            }

            for (auto& pending : m_pending)
            {
                if (pending.state.entity == entity && !pending.state.removed)
                    return &pending.state;
            }
            return nullptr;
        }

        std::size_t FindDenseIndex(Hestia::EntityHandle entity) const noexcept
        {
            if (entity.index >= m_sparse.size())
                return INVALID_INDEX;

            const auto& entry = m_sparse[entity.index];
            return entry.generation == entity.generation ? entry.denseIndex : INVALID_INDEX;
        }

        /// @brief 指定されたEntityのScriptを追加するためのリザーブを行う
        void ReserveFor(Hestia::EntityHandle entity)
        {
            if (entity.index >= m_sparse.size())
                m_sparse.resize(static_cast<std::size_t>(entity.index) + 1);

            // 空きのあるページを使い、全ページが満杯のときだけ増設する
            if (m_denseCount / PAGE_CAPACITY < m_pages.size())
                return;

            // ScriptStateとScriptの配列は、新しいページを作るときだけ確保する
            // 各 Dense 要素を一度ずつ予約できる容量を確保し、削除要求時の確保を避ける
            m_pendingRemovals.reserve(m_denseCount + PAGE_CAPACITY);
            m_pages.push_back(std::make_unique<Page>());

            // 既存ページは動かないため、ScriptRefの参照先は新規要素分だけ更新する
        }

        /// @brief 指定されたindexのScriptを削除する
        /// @details Swap&Popによる高速削除
        void SwapRemove(std::size_t index)
        {
            const auto last = m_denseCount - 1;
            auto& destination = GetPage(index);
            auto& source = GetPage(last);
            const auto slot = index % PAGE_CAPACITY;

            // 削除対象の位置に最後尾のScriptを移動する
            if (index != last)
            {
                if constexpr (std::is_move_assignable_v<T>)
                    destination.scripts[slot] = std::move(source.scripts.back());
                else
                    destination.scripts[slot] = std::as_const(source.scripts.back());
            }

            // 削除対象のStateが残っている間にSparseを解除する
            auto& state = destination.states[slot];
            m_sparse[state.entity.index] = {};

            if (index != last)
            {
                state = std::move(source.states.back());
                if (!state.removed)
                    state.reference->script = &destination.scripts[slot];
                m_sparse[state.entity.index].denseIndex = index;
            }

            source.scripts.pop_back();
            source.states.pop_back();
            --m_denseCount;
        }
        const Hestia::GameEngineAPI& m_engineAPI;
        std::vector<std::unique_ptr<Page>> m_pages;
        std::size_t m_denseCount = 0;
        std::vector<SparseEntry> m_sparse;
        std::list<PendingAdd> m_pending;
        std::vector<Hestia::EntityHandle> m_pendingRemovals;
    };
}

#endif // _SCRIPT_STORAGE_H_
