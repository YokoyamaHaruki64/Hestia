/*=============================================================================

 File   : AssetTraits.h
 Desc   : Asset 型ごとの読み込みと登録後の処理を宣言する。

------------------------------------------------------------------------------

 Date   : 2026/12/20
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _ASSET_TRAITS_H_
#define _ASSET_TRAITS_H_

#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>

#include "Asset/AssetData.h"
#include "Asset/AssetMetadata.h"

namespace Hestia
{
    class Material;
    class MaterialShader;
    class ScreenEffect;
    class LightingShader;

    /// @brief AssetDB で解決した読み込み元。読み込みの間だけ借用する
    struct AssetSource
    {
        const AssetInfo& info;                      // GUID・型・Asset ルートからの相対パス（組み込み Mesh は名前）
        std::string path;                           // 元ファイルの UTF-8 の物理パス。仮想項目では空
        const std::filesystem::path& builtinRoot;   // SDK Asset ルート。Shader の共有 HLSL の検索に使う
    };

    /// @brief 組み込み Mesh の名前・固定 GUID・形状の生成関数
    struct BuiltinMesh
    {
        std::string_view name;
        AssetGuid guid;                             // Scene・Prefab が保存する永続 ID。形状を直しても変えない
        std::unique_ptr<Mesh> (*create)();
    };

    /// @brief 組み込み Mesh の一覧。AssetDB の仮想項目と AssetTraits<Mesh>::Load が同じ表を使う
    std::span<const BuiltinMesh> GetBuiltinMeshes();

    /// @brief Asset 型ごとの読み込みと登録後の処理。AssetSystem は型で分岐せず、これだけを呼ぶ
    /// @note Load は CPU Asset を作って返すだけで登録しない。失敗時は理由をログに出して nullptr を返す。
    /// 登録後の処理が要る型だけが OnRegistered を持つ
    template<class T>
    struct AssetTraits;

    template<>
    struct AssetTraits<Mesh>
    {
        /// @brief .mesh を読むか、組み込み Mesh の形状を作る
        static std::unique_ptr<Mesh> Load(const AssetSource& source);
        /// @brief 境界を確定し、GPU への転送を依頼する
        static void OnRegistered(AssetHandle<Mesh> handle, Mesh& mesh);
    };

    template<>
    struct AssetTraits<Texture>
    {
        /// @brief 画像を 1 枚の 2D の RGBA8 へデコードし、転送まで画素を持たせる
        static std::unique_ptr<Texture> Load(const AssetSource& source);
        /// @brief 画素の転送を依頼し、CPU 側の保持を手放す
        static void OnRegistered(AssetHandle<Texture> handle, Texture& texture);
    };

    template<>
    struct AssetTraits<MaterialShader>
    {
        /// @brief .matsh を解析・コンパイルする
        static std::unique_ptr<MaterialShader> Load(const AssetSource& source);
    };

    template<>
    struct AssetTraits<ScreenEffect>
    {
        /// @brief .scrsh を解析・コンパイルする
        static std::unique_ptr<ScreenEffect> Load(const AssetSource& source);
        /// @brief PSO と途中のテクスチャの準備をレンダー側へ依頼する
        static void OnRegistered(AssetHandle<ScreenEffect> handle, ScreenEffect& effect);
    };

    template<>
    struct AssetTraits<LightingShader>
    {
        /// @brief .litsh を解析・コンパイルする。番号は LightingLibrary が割り当てる
        static std::unique_ptr<LightingShader> Load(const AssetSource& source);
        static void OnRegistered(AssetHandle<LightingShader> handle, LightingShader& shader);
    };

    template<>
    struct AssetTraits<Material>
    {
        /// @brief .material の Shader と Texture を解決して構築する
        static std::unique_ptr<Material> Load(const AssetSource& source);
        /// @brief レンダー側へ定数の転送を要求する
        static void OnRegistered(AssetHandle<Material> handle, Material& material);
    };

    template<>
    struct AssetTraits<Prefab>
    {
        /// @brief 保存済みの Prefab の階層を読む
        static std::unique_ptr<Prefab> Load(const AssetSource& source);
    };
}

#endif // _ASSET_TRAITS_H_
