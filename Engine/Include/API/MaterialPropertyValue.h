/*=============================================================================

 File   : MaterialPropertyValue.h
 Desc   : Material のプロパティ操作で DLL 境界を渡る型を定義する。

------------------------------------------------------------------------------

 Date   : 2026/12/04
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _MATERIAL_PROPERTY_VALUE_H_
#define _MATERIAL_PROPERTY_VALUE_H_

#include <variant>

#include "AssetTypes.h"
#include "Utility/Include/Color.h"
#include "Utility/Include/Math/Matrix3x3.h"
#include "Utility/Include/Math/Matrix4x4.h"
#include "Utility/Include/Math/Vector2.h"
#include "Utility/Include/Math/Vector3.h"
#include "Utility/Include/Math/Vector4.h"

namespace Hestia
{
    using MaterialPropertyID = uint64_t;
    using MaterialPropertyValue = std::variant<
        bool, int32_t, float, Vector2, Vector3, Vector4, Color, HDRColor,
        Matrix3x3, Matrix4x4, AssetHandle<Texture>>;
}

#endif // _MATERIAL_PROPERTY_VALUE_H_
