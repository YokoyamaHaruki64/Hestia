#pragma once

#include <filesystem>
#include <vector>

#include "API/AssetTypes.h"

namespace Hestia
{
    class AssetDB;

    class ModelImporter
    {
    public:
        /// @brief モデルと同じ場所に正規Assetを展開し、AssetDBへ登録する。
        /// @param registered 指定時は、成功した操作が追加した GUID を末尾に記録する。
        static bool Import(const std::filesystem::path& source, AssetDB& database,
            std::vector<AssetGuid>* registered = nullptr);
        /// @brief ファイル名が対応するモデル素材の拡張子を持つかを返す。
        static bool IsSource(const std::filesystem::path& path);
    };
}
