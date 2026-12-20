/*=============================================================================

 File   : AssetDB.h
 Desc   : .metaからAssetの永続ID、種別、Pathを解決する。

------------------------------------------------------------------------------

 Date   : 2026/10/15
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _ASSET_DB_H_
#define _ASSET_DB_H_

#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>

#include "Asset/AssetMetadata.h"

namespace Hestia
{
    /// @brief .metaから作るGUIDとAssetルート相対パスの索引。組み込み Mesh は名前をパスとする仮想項目として持つ
    class AssetDB
    {
    public:
        /// @brief ゲームと SDK の Asset を走査し、ゲーム側で不足した .meta を作成する
        /// @param builtinRoot 読み取り専用の SDK Asset ルート。空ならゲーム側だけを走査する
        /// @note .meta の不正・不足、ルート間を含む相対パスや GUID の重複は、その項目を除いて Error を記録し続ける。
        /// ルートを走査できない場合は Fatal で終了する
        void Initialize(const std::filesystem::path& assetsRoot = "Assets",
            const std::filesystem::path& builtinRoot = {});

        /// @brief 永続IDから元ファイルの情報を取得する。未登録ならnullptr
        const AssetInfo* FindByGuid(const AssetGuid& guid) const;
        /// @brief Assetルート相対パスから元ファイルの情報を取得する。未登録ならnullptr
        const AssetInfo* FindByPath(std::string_view path) const;
        /// @brief 読み込みに渡す元ファイルのUTF-8パスを組み立てる。仮想項目（組み込み Mesh）では空
        std::string SourcePath(const AssetInfo& info) const;
        /// @brief ゲーム Asset ルート相対の保存先を物理パスへ解決する
        std::filesystem::path SourcePath(std::string_view relativePath) const;
        /// @brief シェーダーの共有インクルードに使う SDK Asset ルート
        const std::filesystem::path& GetBuiltinRoot() const { return m_builtinRoot; }
        /// @brief 保存済みの本体と .meta を読み、索引を1件追加する。
        bool RegisterFile(std::string_view relativePath);

        /// @brief Asset の登録情報を DB の次回更新まで借用する。
        const auto& GetEntries() const noexcept { return m_entries; }
        /// @brief 表示用のキャッシュを更新するため、登録内容の世代を返す。
        size_t GetRevision() const noexcept { return m_revision; }
        /// @brief ファイル本体と .meta の移動後に GUID を保ったまま索引を更新する。
        bool UpdatePath(const AssetGuid& guid, std::string_view relativePath);
        /// @brief 未確定の取り込みで追加した Asset の索引を取り消す。
        void Unregister(const AssetGuid& guid);

    private:
        size_t m_revision = 0;                  // 索引を変更するたびに加算する
        std::filesystem::path m_root;           // ゲーム Asset ルート。保存先と相対パスの基準
        std::filesystem::path m_builtinRoot;    // SDK Asset ルート。空なら SDK 側を走査していない
        std::unordered_map<AssetGuid, AssetInfo, AssetGuid::Hash> m_entries;
        std::unordered_map<std::string, AssetGuid> m_paths;     // キーは ASCII 小文字化した相対パス。m_entries と同期する

    };
}

#endif // _ASSET_DB_H_
