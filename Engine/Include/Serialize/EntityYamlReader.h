/*=============================================================================

 File   : EntityYamlReader.h
 Desc   : Scene YAMLからEntityのスナップショットを取得する。

------------------------------------------------------------------------------

 Date   : 2026/11/25
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _ENTITY_YAML_READER_H_
#define _ENTITY_YAML_READER_H_

#include <filesystem>
#include <optional>
#include <vector>

#include "Serialize/SerializedEntity.h"

namespace Hestia
{
    /// @brief Entity階層のYAMLを読み取る。
    class EntityYamlReader
    {
    public:
        /// @brief Scene設定とルートを一度のYAML解析から読み取る。
        static std::optional<SceneSnapshot> LoadSceneSnapshot(const std::filesystem::path& path);
    };
}

#endif // _ENTITY_YAML_READER_H_
