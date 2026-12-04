/*=============================================================================

 File   : RapidYaml.cpp
 Desc   : 共用する RapidYAML の実装をコンパイルする。

------------------------------------------------------------------------------

 Date   : 2026/11/27
 Author : Yokoyama Haruki

=============================================================================*/

#define RYML_SINGLE_HDR_DEFINE_NOW
#include "RapidYaml/rapidyaml.hpp"

#include "RapidYamlIO.h"
#include <ostream>

namespace Hestia
{
    bool WriteYaml(std::ostream& output, const void* context)
    {
        const auto& tree = *static_cast<const ryml::Tree*>(context);
        const auto yaml = ryml::emitrs_yaml<std::string>(tree);
        return static_cast<bool>(output.write(yaml.data(), static_cast<std::streamsize>(yaml.size())));
    }
}
