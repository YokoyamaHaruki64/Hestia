/*=============================================================================

 File   : LightingShader.h
 Desc   : ShadingModel（.litsh）の CPU Asset を宣言する。

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _LIGHTING_SHADER_H_
#define _LIGHTING_SHADER_H_

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "Asset/PropertyLayout.h"

namespace Hestia
{
    inline constexpr std::string_view DEFAULT_LIT_NAME = "DefaultLit";
    inline constexpr std::uint8_t DEFAULT_LIT_ID = 1;       // 0 は None。DefaultLit は必ず最初に読む

    /// @brief ShadingModel を 1 つ定める .litsh。ロード後は id 以外変わらない
    class LightingShader
    {
    public:
        AssetHandle<LightingShader> handle;
        std::string name;
        PropertyLayout layout;                              // Properties の宣言と b6 の配置
        std::uint8_t id = 0;                                // 起動時に割り当てる番号。ファイルには保存しない
        std::vector<std::byte> computeShader;               // GBuffer の画素を計算する CS

        // Forward の Pass が同じ計算を取り込むための本文
        std::string forwardSource;                          // Properties の宣言、本文、共通の関数をまとめた HLSL
        std::filesystem::path sourceFolder;                 // 本文の相対 include を解決する場所
    };
}

#endif // _LIGHTING_SHADER_H_
