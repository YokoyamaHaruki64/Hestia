/*=============================================================================

 File   : Serializer.h
 Desc   : Assetごとの保存データを共通のYAML Treeへ変換する入口

------------------------------------------------------------------------------

 Date   : 2026/11/19
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _SERIALIZER_H_
#define _SERIALIZER_H_

#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

#include "RapidYaml/rapidyaml.hpp"
#include "Serialize/SerializedEntity.h"

namespace Hestia
{
    class Material;
    struct Prefab;
    struct SerializedEntity;

    template<class T>
    struct Serializer;

    template<>
    struct Serializer<Mesh>
    {
        static std::unique_ptr<Mesh> Read(const std::filesystem::path& path);
        static bool Write(const Mesh& mesh, const std::filesystem::path& path);
    };

    /// @brief ルートと子孫をPrefab形式へ変換する
    template<>
    struct Serializer<Prefab>
    {
        /// @brief Prefab全体のYAML Treeを作る
        /// @param root 保存する階層のスナップショット
        /// @param prefabName 空でないUTF-8のPrefab名
        /// @return 変換成功時はTree、不正な保存データではstd::nullopt
        static std::optional<ryml::Tree> Serialize(const SerializedEntity& root, std::string_view prefabName);
    };

    /// @brief 複数ルートとScene固有の値をScene形式へ変換する
    template<>
    struct Serializer<std::span<const SerializedEntity>>
    {
        /// @brief Scene全体のYAML Treeを作る
        /// @param roots 保存するルートの列
        /// @param settings 同じファイルに保存するScene固有の値
        /// @return 変換成功時はTree、不正な保存データではstd::nullopt
        static std::optional<ryml::Tree> Serialize(std::span<const SerializedEntity> roots,
            const SceneSettings& settings = {});
    };

    /// @brief MaterialをShader参照とPropertyの差分を持つ形式へ変換する
    template<>
    struct Serializer<Material>
    {
        /// @brief Material全体のYAML Treeを作る
        /// @param material 保存するMaterial
        /// @return 変換成功時はTree、解決できない参照や不正な値があればstd::nullopt
        static std::optional<ryml::Tree> Serialize(const Material& material);
        static std::optional<ryml::Tree> Serialize(const AssetGuid& shader,
            std::span<const std::pair<std::string_view, SerializedValue>> properties);
    };
}

#endif // _SERIALIZER_H_
