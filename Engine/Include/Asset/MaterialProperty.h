/*=============================================================================

 File   : MaterialProperty.h
 Desc   : Material と MaterialShader で共有する Property を定義する。

------------------------------------------------------------------------------

 Date   : 2026/11/06
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _MATERIAL_PROPERTY_H_
#define _MATERIAL_PROPERTY_H_

#include <array>
#include <optional>
#include <string>

#include "API/MaterialPropertyValue.h"

namespace Hestia
{
    /// @brief Shaderの全Passで共有するProperty定義とGPU配置。
    struct MaterialPropertyDesc
    {
        std::string name;
        MaterialPropertyValue defaultValue;
        uint32_t offset = UINT32_MAX;         // PerMaterial 内のオフセット。Texture の場合は SRV インデックスの位置
        uint32_t size = 0;                    // Reflection が報告したバイト数。
        bool rowMajor = true;                 // 行列の Reflection が row_major を示す場合に設定。-ZprをDXCで指定するため、基本はtrueになる
        std::string displayName;
        std::optional<std::array<float, 2>> range;
        std::string defaultTexture;           // Texture2D の既定に書いた名前。white と black は組み込みで、ほかは Asset のパス
        bool blackFallback = false;           // Texture2D の既定が "black"。未設定・未解決の Texture を黒で補う（既定は白）
    };
}

#endif // _MATERIAL_PROPERTY_H_
