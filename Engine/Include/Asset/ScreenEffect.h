/*=============================================================================

 File   : ScreenEffect.h
 Desc   : 画面全体にかける効果（.scrsh）の CPU Asset を宣言する。

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _SCREEN_EFFECT_H_
#define _SCREEN_EFFECT_H_

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "Asset/PropertyLayout.h"
#include "Graphics/TextureCatalog.h"

namespace Hestia
{
    struct ScreenEffectPass
    {
        std::string name;
        std::vector<std::byte> computeShader;
        std::vector<TextureId> inputs;                      // シェーダーの関数の引数の順
        std::vector<TextureId> outputs;
    };

    /// @brief 画面全体にかける効果の定義。ロード後は変わらず、値は持たない
    class ScreenEffect
    {
    public:
        AssetHandle<ScreenEffect> handle;
        std::string name;
        PropertyLayout layout;                              // Properties の宣言と定数バッファの配置
        std::vector<ScreenEffectPass> passes;

        /// @brief ToneMap の前に実行する効果か。FinalColor を読み書きする効果だけが、ToneMap の後になる
        bool IsHDR() const
        {
            return std::ranges::none_of(passes, [](const ScreenEffectPass& pass)
            {
                return std::ranges::contains(pass.inputs, ViewTextureId::FinalColor) ||
                    std::ranges::contains(pass.outputs, ViewTextureId::FinalColor);
            });
        }
    };
}

#endif // _SCREEN_EFFECT_H_
