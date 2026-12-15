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

#include "Serialize/SerializeFields.h"

namespace Hestia
{
    struct Name
    {
        std::string m_value;

        SERIALIZE_FIELDS(
            ("value", &Name::m_value)
        )
    };

    struct Tag
    {
        std::string m_value;

        SERIALIZE_FIELDS(
            ("value", &Tag::m_value)
        )
    };

    /// @brief 静的なEntityを区別する0バイトTag
    struct StaticTag {};

    struct Layer
    {
        uint32_t m_value = 0;

        SERIALIZE_FIELDS(
            ("value", &Layer::m_value)
        )
    };
}

#endif // _COMPONENT_H_
