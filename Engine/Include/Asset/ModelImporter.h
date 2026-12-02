#pragma once

#include <filesystem>

namespace Hestia
{
    class AssetDB;

    class ModelImporter
    {
    public:
        /// @brief モデルと同じ場所に正規Assetを展開し、AssetDBへ登録する。
        static bool Import(const std::filesystem::path& source, AssetDB& database);
    };
}
