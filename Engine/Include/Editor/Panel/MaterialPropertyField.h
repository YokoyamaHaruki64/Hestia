/*=============================================================================

 File   : MaterialPropertyField.h
 Desc   : シェーダーのPropertiesを編集する共通の欄

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _MATERIAL_PROPERTY_FIELD_H_
#define _MATERIAL_PROPERTY_FIELD_H_

#include "Editor/InspectorProperty.h"

namespace Hestia
{
    class PropertyLayout;
    class PropertyValues;

    /// @brief 宣言順に全 Property の欄を描く。Material Editor、Lighting Window、Volume が使う
    /// @return 値を変えた欄の状態。どの欄も変えていなければ、操作中の欄があるか
    InspectorEditState DrawPropertyValues(const PropertyLayout& layout, PropertyValues& values, InspectorItemFlags flags);
}

#endif // _MATERIAL_PROPERTY_FIELD_H_
