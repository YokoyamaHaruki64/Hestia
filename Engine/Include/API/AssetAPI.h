/*=============================================================================

 File   : AssetAPI.h
 Desc   : Game.dll へ Asset 操作を公開する境界 API。

------------------------------------------------------------------------------

 Date   : 2026/10/15
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _ASSET_API_H_
#define _ASSET_API_H_

#include <string_view>
#include <type_traits>

#include "AssetTypes.h"
#include "MaterialPropertyValue.h"

namespace Hestia
{
    /// @brief AssetSystem の操作を型ごとの関数テーブルとして Game に公開する。
    struct AssetAPI
    {
        /// @brief Asset 型ごとの公開操作。
        template<class T>
        struct Operations
        {
            /// @brief 相対パスまたは組み込み名でロードする。失敗時は無効Handle
            AssetHandle<T> (*Load)(std::string_view path) = nullptr;
            /// @brief Handle に対応する Asset を借用する。不一致時は nullptr。
            T* (*Get)(AssetHandle<T> handle) = nullptr;
            /// @brief 名前 Cache に登録する。失敗時も Asset の所有権を受け取る。
            AssetHandle<T> (*Register)(std::string_view name, T* asset) = nullptr;
            /// @brief 永続参照でロードする。失敗時は無効Handle
            AssetHandle<T> (*LoadByReference)(const AssetGuid& ref) = nullptr;
            /// @brief 保存形式に使う GUID を Handle から得る。
            AssetGuid (*GetGuid)(AssetHandle<T> handle) = nullptr;
        };

        /// @brief Material の解決済みポインタを借用して呼ぶ操作。
        struct MaterialOperations
        {
            bool (*GetProperty)(const Material*, MaterialPropertyID, MaterialPropertyValue&) = nullptr;
            bool (*SetProperty)(Material*, MaterialPropertyID, const MaterialPropertyValue&) = nullptr;
            AssetHandle<MaterialShader> (*GetShader)(const Material*) = nullptr;
            void (*SetShader)(Material*, MaterialShader*) = nullptr;
        };

        Operations<Mesh> mesh;
        Operations<Texture> texture;
        Operations<Prefab> prefab;              // Registerはnullptr
        Operations<Material> material;          // Registerはnullptr
        Operations<MaterialShader> shader;      // Registerはnullptr
        MaterialOperations materialOperations;

        /// @brief 指定された Asset 型の関数テーブルを返す。
        template<class T>
        const Operations<T>& GetOperations() const noexcept
        {
            static_assert(AssetTypeOf<T>() != AssetType::None);
            if constexpr (std::is_same_v<T, Mesh>)
                return mesh;
            else if constexpr (std::is_same_v<T, Texture>)
                return texture;
            else if constexpr (std::is_same_v<T, Prefab>)
                return prefab;
            else if constexpr (std::is_same_v<T, Material>)
                return material;
            else
                return shader;
        }

        /// @brief Game の Material Facade に固有の関数テーブルを渡す。
        const MaterialOperations& GetMaterialOperations() const noexcept { return materialOperations; }
    };

#if defined(HESTIA_ENGINE_INTERNAL)
    /// @brief AssetSystem の static 窓口に結び付けたテーブルを作る
    AssetAPI CreateAssetAPI() noexcept;
#endif
}

#endif // _ASSET_API_H_
