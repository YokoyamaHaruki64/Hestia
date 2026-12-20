/*=============================================================================

 File   : AssetStorage.h
 Desc   : 型別 CPU Asset を所有し、GUID と Handle で検索する。

------------------------------------------------------------------------------

 Date   : 2026/10/15
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _ASSET_STORAGE_H_
#define _ASSET_STORAGE_H_

#include <cstdint>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

#include "API/AssetTypes.h"

namespace Hestia
{
    /// @brief Asset 型ごとの実体と GUID の索引を所有する。
    template<class T>
    class AssetStorage
    {
    public:
        /// @brief 永続参照からロード済みHandleを検索する
        AssetHandle<T> Find(const AssetGuid& ref) const
        {
            const auto found = m_refToHandle.find(ref);
            return found == m_refToHandle.end() ? AssetHandle<T>{} : found->second;
        }

        /// @brief 読み込んだCPU Assetを永続参照で登録する
        /// @return 登録成功時の Handle。同じ参照が登録済みなら無効 Handle（受け取った Asset は破棄する）
        AssetHandle<T> Register(const AssetGuid& ref, std::unique_ptr<T> asset)
        {
            if (!asset || m_slots.size() >= static_cast<std::size_t>(UINT32_MAX))
                return {};

            // キー重複時は Slot を追加せず、受け取った Asset を破棄する
            const AssetHandle<T> handle{ static_cast<uint32_t>(m_slots.size()), 1 };
            if (!m_refToHandle.emplace(ref, handle).second)
                return {};

            // struct 側の public handle と class 側の private m_handle（friend 経由）の両方に対応
            if constexpr (requires { asset->handle; })
                asset->handle = handle;
            else
                asset->m_handle = handle;
            m_slots.push_back({ std::move(asset), handle.generation, ref });
            return handle;
        }

        /// @brief 保存時に使う永続参照を取得する。無効な Handle では空
        AssetGuid GetReference(AssetHandle<T> handle) const
        {
            return Get(handle) != nullptr ? m_slots[handle.index].ref : AssetGuid{};
        }

        /// @brief Index と Generation が一致する Asset を借用する。
        /// @param handle 照合する Handle。
        /// @return Asset への非所有ポインタ。無効または不一致なら nullptr。
        T* Get(AssetHandle<T> handle)
        {
            // 照合処理は const 版に一本化する
            return const_cast<T*>(std::as_const(*this).Get(handle));
        }

        /// @brief Index と Generation が一致する Asset を読み取り専用で借用する。
        /// @param handle 照合する Handle。
        /// @return Asset への非所有ポインタ。無効または不一致なら nullptr。
        const T* Get(AssetHandle<T> handle) const
        {
            if (!handle.IsValid())
                return nullptr;

            const std::size_t index = static_cast<std::size_t>(handle.index);
            if (index >= m_slots.size())
                return nullptr;

            const Slot& slot = m_slots[index];
            if (slot.generation != handle.generation)
                return nullptr;

            return slot.asset.get();
        }

    private:
        // Handle の Index が指す Asset 実体と照合情報
        struct Slot
        {
            std::unique_ptr<T> asset;
            uint32_t generation = 1;    // 削除がないため現状は常に 1
            AssetGuid ref;              // AssetDB の項目の永続参照
        };

        std::vector<Slot> m_slots;                                                     // 添字が Handle の Index に対応する
        std::unordered_map<AssetGuid, AssetHandle<T>, AssetGuid::Hash> m_refToHandle;  // GUID から Handle への索引
    };

    /// @brief 型の一覧の各型に AssetStorage を 1 つずつ持つ
    /// @note 基底クラスは宣言の逆順に破棄されるため、一覧で先に並べた型（参照される側）ほど後に破棄する
    template<class List>
    struct AssetStorageSet;

    template<class... Types>
    struct AssetStorageSet<TypeList<Types...>> : AssetStorage<Types>...
    {
    };
}

#endif // _ASSET_STORAGE_H_
