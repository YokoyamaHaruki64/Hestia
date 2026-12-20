/*=============================================================================

 File   : AssetLoader.h
 Desc   : Asset 型ごとのファイルロード境界を宣言する。

------------------------------------------------------------------------------

 Date   : 2026/10/15
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _ASSET_LOADER_H_
#define _ASSET_LOADER_H_

#include <filesystem>
#include <string_view>

#include "Asset/AssetData.h"

namespace Hestia
{
    class GraphicsSystem;
    class Material;
    class MaterialShader;
    class AssetDB;
    struct AssetInfo;

    template<class T>
    class AssetLoader;

    /// @brief 独立した .mesh を復元する
    template<>
    class AssetLoader<Mesh>
    {
    public:
        /// @brief Mesh ファイルを読み、CPU Asset を登録する
        AssetHandle<Mesh> Load(const AssetGuid& guid, const std::filesystem::path& path);
    };

    /// @brief 保存済み Prefab を復元する
    template<>
    class AssetLoader<Prefab>
    {
    public:
        /// @brief 保存済み Prefab を読み込み、登録する
        AssetHandle<Prefab> Load(const AssetInfo& info, const AssetDB& database);
    };

    /// @brief Texture Asset のデコードと GPU Upload 境界。
    template<>
    class AssetLoader<Texture>
    {
    public:
        /// @brief GPU Upload 先を設定する
        /// @param graphics null でない、本 Loader より長く生存する GraphicsSystem
        void Initialize(GraphicsSystem* graphics);

        /// @brief 画像をデコードし CPU Texture と GPU Texture を登録する。
        /// @param ref 登録するAssetの永続参照
        /// @param path 画像ファイルへの Path。
        /// @return CPU 登録済み Handle。読込または登録失敗時は無効 Handle。
        /// @note GPU Upload 失敗時も CPU Asset を保持し、有効 Handle を返す。
        AssetHandle<Texture> Load(const AssetGuid& ref, std::string_view path);

    private:
        GraphicsSystem* m_graphics = nullptr;   // GPU Upload 先。AssetSystem から借用する非所有参照
    };

    /// @brief MaterialShader の解析、コンパイル、登録境界。
    template<>
    class AssetLoader<MaterialShader>
    {
    public:
        /// @brief AssetDB の情報で .matsh をロードする。
        /// @param ref 登録するAssetの永続参照
        /// @param path .matsh ファイルへの UTF-8 パス。
        /// @param builtinRoot 共有 HLSL を検索する SDK Asset ルート
        /// @return CPU Asset の Handle。読込、解析、コンパイル、登録失敗時は無効。
        AssetHandle<MaterialShader> Load(const AssetGuid& ref, std::string_view path,
            const std::filesystem::path& builtinRoot = {});
    };

    /// @brief 単独の.materialを読み込み、検証済みのMaterialを登録する
    template<>
    class AssetLoader<Material>
    {
    public:
        /// @brief ShaderとTextureを解決してMaterialを構築する
        /// @param ref 登録するAssetの永続参照
        /// @param path .materialファイルへのUTF-8パス
        /// @return ロード済みHandle。構文・参照・値の検証に失敗した場合は無効Handle
        AssetHandle<Material> Load(const AssetGuid& ref, std::string_view path);
    };
}

#endif // _ASSET_LOADER_H_
