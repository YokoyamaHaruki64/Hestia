/*=============================================================================

 File   : AssetSystem.h
 Desc   : Asset参照を解決し、ロードとCPU・GPUへの登録をつなぐ。

------------------------------------------------------------------------------

 Date   : 2026/10/15
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _ASSET_SYSTEM_H_
#define _ASSET_SYSTEM_H_

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>

#include "Asset/AssetDB.h"
#include "Asset/AssetLoader.h"
#include "Asset/AssetStorage.h"
#include "Asset/Material.h"
#include "Asset/MaterialShader.h"

namespace Hestia
{
    class GraphicsSystem;

    /// @brief Asset のロードと寿命を管理する。
    class AssetSystem
    {
    public:
        /// @brief Sceneのファイル索引をEngine内部で参照する。
        AssetDB& GetDatabase() noexcept { return m_assetDB; }

        /// @brief 静的な Scene API が稼働中の Asset 索引を借用する。
        static const AssetDB* GetActiveDatabase() noexcept { return s_instance ? &s_instance->m_assetDB : nullptr; }

        /// @brief 未初期化の AssetSystem を生成する。
        AssetSystem() = default;

        /// @brief 初期化済みなら所有 Asset と接続を解放する。
        ~AssetSystem();

        AssetSystem(const AssetSystem&) = delete;
        AssetSystem& operator=(const AssetSystem&) = delete;

        /// @brief GraphicsSystem を借用して Asset 管理を開始する。
        /// @param graphics 本 System より長く生存する非所有 GraphicsSystem。未初期化でも受理する。
        /// @param assetsRoot 保存先を兼ねるゲーム側のアセットディレクトリ
        /// @param builtinRoot SDK の読み取り専用アセットディレクトリ。空なら SDK 側の走査を省略
        /// @return 初期化成功: true / null Graphics または別の稼働中 instance: false。
        /// @note Graphics が未初期化の場合も CPU Cache を利用できる。GPU Upload は失敗する。
        bool Initialize(GraphicsSystem* graphics, const std::filesystem::path& assetsRoot,
            const std::filesystem::path& builtinRoot = {});

        /// @brief Asset を破棄して singleton 接続を解除する。
        void Finalize();

        /// @brief Assetルート相対パスから主Assetをロードする
        /// @param path 拡張子付きの相対パス。組み込み・手動登録には登録名を使用
        /// @return ロード済み Handle。未登録・型不一致・ロード失敗時は無効 Handle。
        template<class T>
        static AssetHandle<T> Load(std::string_view path);

        /// @brief 永続GUIDから型付きAssetをロードする
        template<class T>
        static AssetHandle<T> Load(const AssetGuid& ref);

        /// @brief 登録済みMaterialのShader参照とPropertyを保存する
        /// @param handle 保存するMaterial
        /// @param path Assetルート相対の保存先。空なら元ファイルまたは自動命名を使う
        /// @return 成功時は確定した相対パス、失敗時はstd::nullopt
        static std::optional<std::string> Save(AssetHandle<Material> handle, std::string_view path = {});

        /// @brief ロード済みの編集可能な Asset を現在のパスへ書き出す
        /// @return 成功時は相対パス。未登録、未ロード、保存対象外、書き込み失敗は std::nullopt
        static std::optional<std::string> Save(const AssetGuid& guid);

        /// @brief 取得済みのSceneスナップショットを保存する
        /// @param roots 保存するルートの列
        /// @param path Assetルート相対の保存先。空なら自動命名を使う
        /// @param settings 同じファイルに保存するScene固有の値
        /// @return 成功時は確定した相対パス、失敗時はstd::nullopt
        static std::optional<std::string> Save(std::span<const SerializedEntity> roots, std::string_view path = {},
            const SceneSettings& settings = {});

        /// @brief 取得済みのPrefab階層を保存する
        /// @param root 保存するルートと子孫
        /// @param prefabName ファイルに保存するPrefab名
        /// @param path Assetルート相対の保存先。空なら自動命名を使う
        /// @return 成功時は確定した相対パス、失敗時はstd::nullopt
        static std::optional<std::string> Save(const SerializedEntity& root, std::string_view prefabName,
            std::string_view path = {});

        /// @brief 保存に使う永続参照を取得する。参照がないAssetは空
        template<class T>
        static AssetGuid GetReference(AssetHandle<T> handle);

        /// @brief Handle に対応する Asset を借用する。
        /// @param handle 取得する Asset の Handle。
        /// @return Asset への非所有ポインタ。初期化前後や不一致時は nullptr。
        /// @note 返されたポインタは Finalize まで有効。
        template<class T>
        static T* Get(AssetHandle<T> handle);

        /// @brief 永続GUIDからロード済みの Asset を借用する
        /// @return ロード済みなら非所有参照、未登録または未ロードなら nullptr
        template<class T>
        static const T* GetLoaded(const AssetGuid& guid)
        {
            if (!s_instance || !guid)
                return nullptr;

            const auto& storage = std::get<AssetStorage<T>>(s_instance->m_storages);
            return storage.Get(storage.Find(guid));
        }

        /// @brief CPU Asset の所有権を受け取り、名前 Cache に登録する。
        /// @param name ASCII 英字の大小を区別しない一意な Asset 名。
        /// @param asset 登録する Asset。呼び出し時点で所有権が移る。
        /// @return 登録成功時の Handle。失敗時は無効 Handle。
        /// @note Mesh は無効なデータを拒否する。GPU Upload 失敗後も CPU Asset と Handle を保持する。
        /// @note Texture の手動登録は拒否する。受け取った Asset の所有権は失敗時も消費する。
        /// @note Material は Shader を設定してから登録する。
        template<class T>
        static AssetHandle<T> Register(std::string_view name, T* asset);

    private:
        // 明示パスを検証するか、既存ファイル・.meta・索引と衝突しない新規の相対パスを決める
        std::optional<std::string> ResolveSavePath(std::string_view path, std::string_view extension,
            std::string_view name, std::string_view defaultName);

        // Serializer で YAML を作り、.meta の確定・本体の書き出し・索引登録を順に行う
        template<class T, class... Args>
        std::optional<std::string> SaveFile(const std::string& path, bool replaceExisting, Args&&... args);

        // 永続参照のキャッシュを確認し、未ロードなら組み込み Mesh の生成か型別 Loader で読み込む
        template<class T>
        AssetHandle<T> LoadReference(const AssetGuid& ref, const AssetInfo* info);

        // 型ごとの事前条件と名前の衝突を検証してから名前索引へ登録する
        template<class T>
        AssetHandle<T> RegisterNamed(std::string_view name, std::unique_ptr<T> asset);

        // Loader が生成・検証した CPU Asset を永続参照で登録する
        template<class T>
        static AssetHandle<T> RegisterFromLoader(
            const AssetGuid& ref, std::unique_ptr<T> asset);

        // 型に対応する Loader を m_loaders から取り出す
        template<class T>
        AssetLoader<T>& GetLoader();

        // 型に対応する Storage を m_storages から取り出す
        template<class T>
        AssetStorage<T>& GetStorage();

        // 登録経路によらず Mesh の境界を確定し、GPU へ Upload する
        void OnRegistered(AssetHandle<Mesh> handle, Mesh& mesh);

        template<class T>
        friend class AssetLoader;

        AssetDB m_assetDB;
        std::tuple<
            AssetLoader<Mesh>,
            AssetLoader<Prefab>,
            AssetLoader<Texture>,
            AssetLoader<MaterialShader>,
            AssetLoader<Material>
        > m_loaders;

        std::tuple<
            AssetStorage<Mesh>,
            AssetStorage<Texture>,
            AssetStorage<MaterialShader>,
            AssetStorage<Material>,
            AssetStorage<Prefab>
        > m_storages;

        GraphicsSystem* m_graphics = nullptr;   // 本 System より長く生存する非所有参照

        static AssetSystem* s_instance;         // 静的 API が参照する稼働中の instance。Initialize 成功から Finalize まで有効
    };
}

#endif // _ASSET_SYSTEM_H_
