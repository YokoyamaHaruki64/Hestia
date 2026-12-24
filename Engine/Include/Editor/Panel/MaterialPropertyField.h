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
    class PropertyLayout;
    class PropertyValues;
    struct MaterialPropertyDesc;

    /// @brief Property の値を、型と範囲に合う欄で編集する。Material Editor、Lighting Window、Volume が使う
    InspectorEditState DrawMaterialProperty(const char* name, const MaterialPropertyDesc& property,
        MaterialPropertyValue& value, InspectorItemFlags flags);

    /// @brief 宣言順に全 Property の欄を描く
    InspectorEditState DrawPropertyValues(const PropertyLayout& layout, PropertyValues& values, InspectorItemFlags flags);
}

#endif // _MATERIAL_PROPERTY_FIELD_H_
