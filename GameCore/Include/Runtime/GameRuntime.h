/*=============================================================================

 File   : GameRuntime.h
 Desc   : Game.dll 内部の Script 実行と Facade の寿命を管理する。

------------------------------------------------------------------------------

 Date   : 2026/11/13
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _GAME_CORE_GAME_RUNTIME_H_
#define _GAME_CORE_GAME_RUNTIME_H_

#include <memory>
#include <typeindex>
#include <unordered_map>
#include <utility>
#include <vector>

#include "ScriptStorage.h"
#include "GameCore/Include/API/GameRuntimeAPI.h"
#include "Engine/Include/API/AssetTypes.h"

namespace HestiaGame::Detail
{
    /// @brief Engine から受け取る API と型ごとの ScriptStorage を管理する。
    class GameRuntime
    {
    public:
        /// @brief 型登録を実行して Runtime を生成する。
        /// @note 型登録の関数は Game 内で呼ぶ。null の場合は空の Runtime を生成する。
        static GameRuntime* Create(const Hestia::GameEngineAPI* api, bool (*registerScripts)());
        /// @brief Script を解放し、Facade の接続を解除する
        ~GameRuntime() { Finalize(); }
        void Finalize();
        void Run(ScriptPhase phase);
        void EndFrame();
        bool FlushScripts(bool startScripts);
        void ClearSceneScripts();
        bool QueryAttachedScripts(const Hestia::EntityHandle* entities, std::size_t count,
            Hestia::ScriptQueryMode mode, void* context, Hestia::ScriptAttachmentVisitor visitor) const;
        bool ReadScriptField(Hestia::EntityHandle entity, Hestia::AssetGuid guid, std::string_view name,
            void* context, Hestia::ScriptFieldVisitor visitor) const;
        bool WriteScriptField(Hestia::EntityHandle entity, Hestia::AssetGuid guid, std::string_view name,
            const Hestia::SerializedValue& value);
        Hestia::SceneScriptResult AttachSceneScript(Hestia::EntityHandle entity, Hestia::AssetGuid guid);
        void QueryRegisteredScripts(void* context, Hestia::RegisteredScriptVisitor visitor) const;
        bool DetachSceneScript(Hestia::EntityHandle entity, Hestia::AssetGuid guid);
        void OnEntityActiveChanged(Hestia::EntityHandle entity, bool active);

        const Hestia::GameEngineAPI& GetEngineAPI() const noexcept { return m_engineAPI; }

        /// @brief 初期化の型登録工程で具象 Script 型を登録する。
        /// @tparam T 登録する Script 型。
        /// @param guid Script Assetの永続GUID。
        /// @param className Game の生存中に有効な型名。手動登録では省略できる。
        /// @param read,readAll,write 生成されたフィールド操作。保存フィールドなしなら省略する。
        /// @return 登録成功時は true。
        template<class T>
        bool RegisterScript(Hestia::AssetGuid guid, std::string_view className = {},
            SerializeController::Reader read = nullptr, SerializeController::ReadAllFields readAll = nullptr,
            SerializeController::Writer write = nullptr)
        {
            if (!m_initializing || !guid || FindStorage<T>() != nullptr || m_guidStorageIndices.contains(guid))
                return false;
            if (readAll && !std::is_default_constructible_v<T>)
                return false;

            // C++型と永続GUIDを同じStorageの添字に結び付ける
            auto storage = std::make_unique<ScriptStorage<T>>(m_engineAPI, className, read, readAll, write);
            const auto index = m_storages.size();
            m_storages.reserve(index + 1);
            m_storageGuids.reserve(index + 1);
            m_storageIndices.emplace(typeid(T), index);
            m_guidStorageIndices.emplace(guid, index);
            m_storages.push_back(std::move(storage));
            m_storageGuids.push_back(guid);
            return true;
        }

        template<class T, class... Args>
        ScriptRef<T> AddScript(Hestia::EntityHandle entity, Args&&... args)
        {
            if (!m_initialized)
                return {};

            auto* storage = FindStorage<T>();
            if (storage == nullptr || !m_engineAPI.entity->Exists(entity))
                return {};

            // Script のコンストラクターの例外は Script の不具合として記録して続ける
            try
            {
                return storage->Add(entity, ++m_lastAttachment, m_startScripts, std::forward<Args>(args)...);
            }
            catch (...)
            {
                Logger::Error("GameRuntime failed to construct a Script");
                return {};
            }
        }

        template<class T>
        ScriptRef<T> GetScript(Hestia::EntityHandle entity)
        {
            auto* storage = FindStorage<T>();
            return storage != nullptr ? storage->Get(entity) : ScriptRef<T>{};
        }

        template<class T>
        bool RemoveScript(Hestia::EntityHandle entity)
        {
            if (!m_initialized)
                return false;
            auto* storage = FindStorage<T>();
            if (storage == nullptr)
                return false;

            return storage->Remove(entity);
        }

        template<class T>
        bool SetScriptEnabled(Hestia::EntityHandle entity, bool enabled)
        {
            if (!m_initialized)
                return false;
            auto* storage = FindStorage<T>();
            if (storage == nullptr || !m_engineAPI.entity->Exists(entity))
                return false;

            return storage->SetEnabled(entity, enabled);
        }

        template<class T>
        std::vector<Hestia::EntityHandle> FindEntitiesWithScript() const
        {
            const auto* storage = FindStorage<T>();
            return storage != nullptr ? storage->FindEntities() : std::vector<Hestia::EntityHandle>{};
        }

    private:
        // Create で API と型登録を検証してから生成する
        explicit GameRuntime(const Hestia::GameEngineAPI& api) : m_engineAPI(api) {}
        // 全 Storage の追加・削除を反映し、Entity からの逆引き索引を同期する
        void CommitAttachments();

        // 配信待ちの Entity Active 変更
        struct ActiveChange
        {
            Hestia::EntityHandle entity;
            bool active;
            std::size_t lastAttachment;     // 変更時点の m_lastAttachment。後からアタッチした Script には配信しない
        };

        // C++ 型から登録済みの ScriptStorage を引く。未登録なら null
        template<class T>
        ScriptStorage<T>* FindStorage() const noexcept
        {
            const auto it = m_storageIndices.find(typeid(T));
            return it == m_storageIndices.end() ? nullptr : static_cast<ScriptStorage<T>*>(m_storages[it->second].get());
        }

        const Hestia::GameEngineAPI& m_engineAPI;                       // Engine が所有する API テーブルへの非所有参照
        std::vector<std::unique_ptr<IScriptStorage>> m_storages;        // 型の登録順。添字を各索引で Storage 番号として共有する
        std::unordered_map<std::type_index, std::size_t> m_storageIndices;  // C++ 型から m_storages の添字
        std::vector<Hestia::AssetGuid> m_storageGuids;                  // m_storages と同じ添字で永続 GUID を保持する
        std::unordered_map<Hestia::AssetGuid, std::size_t, Hestia::AssetGuid::Hash> m_guidStorageIndices;  // 永続 GUID から m_storages の添字
        AttachedScriptIndices m_entityScripts;                          // Entity から確定済み Script の Storage 添字。Flush で同期する
        std::vector<ActiveChange> m_activeChanges;                      // 空でない間は Active 変更を配信中
        std::size_t m_lastAttachment = 0;                               // 最後に払い出した Attachment 番号。アタッチごとに前置インクリメントする
        bool m_initializing = false;                                    // 型登録工程の間だけ true
        bool m_initialized = false;                                     // false の間は Script の追加・削除と更新を拒否する
        bool m_startScripts = true;                                     // false の間は追加した Script を StartSceneScripts まで開始しない
    };
}

#endif // _GAME_CORE_GAME_RUNTIME_H_
