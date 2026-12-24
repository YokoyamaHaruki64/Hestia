/*=============================================================================

 File   : MaterialPropertyField.h
 Desc   : シェーダーのPropertiesを編集する共通の欄

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _MATERIAL_PROPERTY_FIELD_H_
#define _MATERIAL_PROPERTY_FIELD_H_

#include "API/MaterialPropertyValue.h"
#include "Editor/InspectorProperty.h"

namespace Hestia
{
    struct MaterialPropertyDesc;

    /// @brief Property の値を、型と範囲に合う欄で編集する
    InspectorEditState DrawMaterialProperty(const char* name, const MaterialPropertyDesc& property,
        MaterialPropertyValue& value, InspectorItemFlags flags);
}

#endif // _MATERIAL_PROPERTY_FIELD_H_
