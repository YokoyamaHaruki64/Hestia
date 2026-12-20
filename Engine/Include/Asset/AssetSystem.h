/*=============================================================================

 File   : AssetSystem.h
 Desc   : Asset参照を解決し、型ごとの読み込みと登録をつなぐ。

------------------------------------------------------------------------------

 Date   : 2026/10/15
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _ASSET_SYSTEM_H_
#define _ASSET_SYSTEM_H_

#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "Asset/AssetDB.h"
#include "Asset/AssetStorage.h"
#include "Asset/Material.h"
#include "Asset/MaterialShader.h"

namespace Hestia
{
    /// @brief Asset のロードと寿命を管理する。
    /// @note 型による分岐を持たない。型ごとの読み込みと登録後の処理は AssetTraits<T> に置く
    class AssetSystem
    {
    public:
        /// @brief Sceneのファイル索引をEngine内部で参照する。
        AssetDB& GetDatabase() noexcept { return m_assetDB; }

        /// @brief 静的な Scene API が稼働中の Asset 索引を借用する。
        static const AssetDB* GetActiveDatabase() noexcept { assert(s_instance); return &s_instance->m_assetDB; }

        /// @brief 未初期化の AssetSystem を生成する。
        AssetSystem() = default;

        /// @brief 初期化済みなら所有 Asset を解放する。
        ~AssetSystem();

        AssetSystem(const AssetSystem&) = delete;
        AssetSystem& operator=(const AssetSystem&) = delete;

        /// @brief Asset ルートを索引化して Asset 管理を開始する。
        /// @param assetsRoot 保存先を兼ねるゲーム側のアセットディレクトリ
        /// @param builtinRoot SDK の読み取り専用アセットディレクトリ。空なら SDK 側の走査を省略
        /// @pre 別の instance が稼働していない。GPU 転送のため Graphics を先に初期化している
        /// @note Asset ルートを走査できない場合は Fatal で終了する
        void Initialize(const std::filesystem::path& assetsRoot, const std::filesystem::path& builtinRoot = {});

        /// @brief Asset を破棄して singleton 接続を解除する。
        /// @pre Graphics を先に終了し、レンダースレッドが CPU Asset を借用していない
        void Finalize();

        /// @brief Assetルート相対パスから主Assetをロードする
        /// @param path 拡張子付きの相対パス。組み込み Mesh は名前（`Cube` など）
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

        /// @brief 保存に使う永続参照を取得する。無効な Handle では空
        template<class T>
        static AssetGuid GetReference(AssetHandle<T> handle);

        /// @brief Handle に対応する Asset を借用する。
        /// @param handle 取得する Asset の Handle。
        /// @return Asset への非所有ポインタ。不一致時は nullptr。
        /// @note 返されたポインタは Finalize まで有効。
        template<class T>
        static T* Get(AssetHandle<T> handle);

        /// @brief 永続GUIDからロード済みの Asset を借用する
        /// @return ロード済みなら非所有参照、未登録または未ロードなら nullptr
        template<class T>
        static const T* GetLoaded(const AssetGuid& guid)
        {
            assert(s_instance);
            if (!guid)
                return nullptr;

            const auto& storage = s_instance->GetStorage<T>();
            return storage.Get(storage.Find(guid));
        }

    private:
        // 明示パスを検証するか、既存ファイル・.meta・索引と衝突しない新規の相対パスを決める
        std::optional<std::string> ResolveSavePath(std::string_view path, std::string_view extension,
            std::string_view name, std::string_view defaultName);

        // Serializer で YAML を作り、.meta の確定・本体の書き出し・索引登録を順に行う
        template<class T, class... Args>
        std::optional<std::string> SaveFile(const std::string& path, bool replaceExisting, Args&&... args);

        // キャッシュを確認し、未ロードなら AssetTraits<T> で読み込んで登録する
        template<class T>
        AssetHandle<T> LoadEntry(const AssetInfo& info);

        // 型に対応する Storage を取り出す
        template<class T>
        AssetStorage<T>& GetStorage() { return *m_storages; }
        template<class T>
        const AssetStorage<T>& GetStorage() const { return *m_storages; }

        AssetDB m_assetDB;
        std::optional<AssetStorageSet<AssetTypeList>> m_storages;   // Initialize で作り、Finalize で一覧の逆順に破棄する

        static AssetSystem* s_instance;         // 静的 API が参照する稼働中の instance。Initialize 成功から Finalize まで有効
    };
}

#endif // _ASSET_SYSTEM_H_
