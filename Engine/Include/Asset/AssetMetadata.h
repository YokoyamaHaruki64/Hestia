/*=============================================================================

 File   : AssetMetadata.h
 Desc   : Assetのメタデータ入出力と走査を提供する。

------------------------------------------------------------------------------

 Date   : 2026/11/25
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _ASSET_METADATA_H_
#define _ASSET_METADATA_H_

#include "Engine/Include/API/AssetTypes.h"

#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Hestia
{
    /// @brief 正規 Asset ファイルの索引情報
    struct AssetInfo
    {
        AssetGuid guid;
        AssetType type = AssetType::Mesh;
        std::string path;               // 所属する Asset ルートからの相対パス
        bool builtin = false;           // true なら読み取り専用の SDK Asset ルートに属する
        bool isVirtual = false;         // true なら物理ファイルを持たない仮想項目（組み込み Mesh。path は名前）
        bool linear = false;            // true なら色でなくデータとして読む Texture（法線、Roughness など）
    };

    namespace AssetMetadata
    {
        /// @brief Asset 本体に対応する .meta ファイルのパスを返す。
        std::filesystem::path MetadataPath(std::filesystem::path source);

        /// @brief GUID文字列を解釈する。失敗時は空のGUID
        AssetGuid ParseGuid(std::string_view text);
        /// @brief YAMLや生成キャッシュで使うハイフン付きGUIDを返す
        std::string FormatGuid(AssetGuid guid);
        /// @brief 新しい Asset GUID を発行する。失敗時は空。
        AssetGuid GenerateGuid();

        /// @brief 拡張子から正規 Asset の種別を得る。管理対象外は None。
        AssetType GetType(const std::filesystem::path& path);
        /// @brief 元Assetの既存メタデータを検証して読み込む。
        bool Read(const std::filesystem::path& source, AssetInfo& info, std::string& error);
        /// @brief 確定済みの型と GUID を新規 .meta に書き込む。
        bool Write(const std::filesystem::path& source, const AssetInfo& info, std::string& error);
        /// @brief 既存のメタデータを検証してから不足分を作り、索引の材料を返す。
        /// @param extensions 空なら全対応拡張子を対象とする。
        /// @param entries 検証を通った項目
        /// @param rejected 結果から除いた項目の理由。.meta の不正・必須の .meta の不足・GUID の重複（重複したすべて）・作成の失敗
        /// @param warnings 元ファイルのない .meta など、結果に影響しない注意
        /// @param error 走査そのものができない場合の理由
        /// @param createMissingMetadata false の場合は不足した .meta を除く理由とする
        /// @return 走査を最後まで行えた: true / ルートを読めない・未対応の拡張子の指定: false
        bool Scan(const std::filesystem::path& root, std::span<const std::string_view> extensions,
            std::vector<AssetInfo>& entries, std::vector<std::string>& rejected, std::vector<std::string>& warnings,
            std::string& error, bool createMissingMetadata = true);
    }
}

#endif // _ASSET_METADATA_H_
