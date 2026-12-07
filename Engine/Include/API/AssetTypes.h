/*=============================================================================

 File   : AssetTypes.h
 Desc   : Asset API で共有する識別子と参照型を定義する。

------------------------------------------------------------------------------

 Date   : 2026/11/25
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _ASSET_TYPES_H_
#define _ASSET_TYPES_H_

#include <array>
#include <cstdint>
#include <functional>
#include <type_traits>

namespace Hestia
{
    struct Mesh;
    struct Texture;
    class Material;
    struct Prefab;
    class MaterialShader;

    /// @brief メタデータと Inspector が共有する Asset 種別。
    enum class AssetType { Mesh, Texture, MaterialShader, Prefab, Scene, Script, Material, None };

    /// @brief Engine の Asset 実体型から種別を求める。
    template<class T>
    constexpr AssetType AssetTypeOf() noexcept
    {
        using Asset = std::remove_cv_t<T>;
        if constexpr (std::is_same_v<Asset, Mesh>) return AssetType::Mesh;
        if constexpr (std::is_same_v<Asset, Texture>) return AssetType::Texture;
        if constexpr (std::is_same_v<Asset, MaterialShader>) return AssetType::MaterialShader;
        if constexpr (std::is_same_v<Asset, Prefab>) return AssetType::Prefab;
        if constexpr (std::is_same_v<Asset, Material>) return AssetType::Material;
        return AssetType::None;
    }

    /// @brief 正規 Asset ファイルの永続 ID
    struct AssetGuid
    {
        std::array<uint64_t, 2> m_words{};
        bool operator==(const AssetGuid&) const = default;
        explicit operator bool() const { return m_words[0] != 0 || m_words[1] != 0; }

        struct Hash
        {
            size_t operator()(const AssetGuid& guid) const noexcept
            {
                return std::hash<uint64_t>{}(guid.m_words[0]) ^
                    (std::hash<uint64_t>{}(guid.m_words[1]) >> 1);
            }
        };
    };

    /// @brief Asset 型と Index / Generation を組み合わせた識別子。
    template<class T>
    struct AssetHandle
    {
        /// @brief AssetStorage と GPUResourceStorage で共有する Index。
        uint32_t m_index = UINT32_MAX;

        /// @brief 将来の Index 再利用に備える世代番号。
        uint32_t m_generation = 0;

        /// @brief 無効値でないかを確認する。
        /// @return Index が無効値でない場合: true。
        bool IsValid() const
        {
            return m_index != UINT32_MAX;
        }
    };
}

#endif // _ASSET_TYPES_H_
