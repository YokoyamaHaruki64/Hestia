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
    class AssetSystem;

    /// @brief AssetSystem の操作を型ごとの関数テーブルとして Game に公開する。
    /// @note 未接続時の各ポインタは nullptr。
    class AssetAPI
    {
    public:
        /// @brief 初期化済み AssetSystem の操作を接続する。
        /// @param system AssetAPI の利用期間を通じて生存する AssetSystem。
        void Initialize(AssetSystem* system);

        /// @brief AssetSystem の操作との接続を解除する。
        void Finalize();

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

        /// @brief 指定された Asset 型の関数テーブルを返す。
        template<class T>
        const Operations<T>& GetOperations() const noexcept
        {
            static_assert(AssetTypeOf<T>() != AssetType::None);
            if constexpr (std::is_same_v<T, Mesh>)
                return m_mesh;
            else if constexpr (std::is_same_v<T, Texture>)
                return m_texture;
            else if constexpr (std::is_same_v<T, Prefab>)
                return m_prefab;
            else if constexpr (std::is_same_v<T, Material>)
                return m_material;
            else
                return m_shader;
        }

        /// @brief Material の解決済みポインタを借用して呼ぶ操作。
        struct MaterialOperations
        {
            bool (*GetProperty)(const Material*, MaterialPropertyID, MaterialPropertyValue&) = nullptr;
            bool (*SetProperty)(Material*, MaterialPropertyID, const MaterialPropertyValue&) = nullptr;
            AssetHandle<MaterialShader> (*GetShader)(const Material*) = nullptr;
            void (*SetShader)(Material*, MaterialShader*) = nullptr;
        };

        /// @brief Game の Material Facade に固有の関数テーブルを渡す。
        const MaterialOperations& GetMaterialOperations() const noexcept { return m_materialOperations; }

    private:
        Operations<Mesh> m_mesh;
        Operations<Texture> m_texture;
        Operations<Prefab> m_prefab;            // Registerはnullptr
        Operations<Material> m_material;        // Registerはnullptr
        Operations<MaterialShader> m_shader;    // Registerはnullptr
        MaterialOperations m_materialOperations;
    };
}

#endif // _ASSET_API_H_
