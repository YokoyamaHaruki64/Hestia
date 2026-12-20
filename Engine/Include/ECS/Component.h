/*=============================================================================

 File   : Component.h
 Desc   : すべてのEntityが保持する基本Componentを定義する。

------------------------------------------------------------------------------

 Date   : 2026/10/16
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _COMPONENT_H_
#define _COMPONENT_H_

#include <cstdint>
#include <string>

#include "Engine/Include/API/SerializeFields.h"

namespace Hestia
{
    struct Name
    {
        std::string value;

        SERIALIZE_FIELDS(
            ("value", &Name::value)
        )
    };

    struct Tag
    {
        std::string value;

        SERIALIZE_FIELDS(
            ("value", &Tag::value)
        )
    };

    /// @brief 静的なEntityを区別する0バイトTag
    struct StaticTag {};

    struct Layer
    {
        uint32_t value = 0;

        SERIALIZE_FIELDS(
            ("value", &Layer::value)
        )
    };
}

#endif // _COMPONENT_H_
