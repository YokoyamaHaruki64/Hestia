/*=============================================================================

 File   : RenderDirty.h
 Desc   : 描画用の配列との対応と、まだ書いていない変更を持つ Component を定義する。

------------------------------------------------------------------------------

 Date   : 2026/12/23
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _RENDER_DIRTY_H_
#define _RENDER_DIRTY_H_

#include <cstdint>

#include "Graphics/RenderObjects.h"

namespace Hestia
{
    /// @brief 描画用の配列との対応と、まだ書いていない変更を持つ。MeshRenderer と一緒に着脱する
    /// @note 値は残りの書き込み回数。変更のたびに枠の数へ戻し、書くたびに 1 減らすので、全部の枠へ反映される
    struct RenderDirty
    {
        static constexpr std::uint8_t WRITE_COUNT = 2;     // 受け渡し枠の数

        RenderId renderId;                          // 描ける状態で初めて出会ったときに取り、非表示の間も持ち続ける
        std::uint8_t transformDirty = WRITE_COUNT;  // 行列・AABB。0 なら書くものがない
        std::uint8_t assetDirty = WRITE_COUNT;      // Mesh・Material・上書き値。立てるときは必ず transformDirty も立てる
        bool wasActive = false;                     // 前に見た Entity の Active。切り替えの検出に使う

        RenderDirty() = default;
        RenderDirty(RenderDirty&&) noexcept = default;
        RenderDirty& operator=(RenderDirty&&) noexcept = default;
        /// @brief 番号は写らないので、コピー先は全部を書き直す状態にする
        RenderDirty(const RenderDirty&) noexcept : RenderDirty() {}
        RenderDirty& operator=(const RenderDirty&) noexcept { return *this = RenderDirty{}; }

        /// @brief 移動だけのときに使う。Mesh と Material は書き直さない
        void MarkTransform() { transformDirty = WRITE_COUNT; }
        /// @brief 移動以外の変更で使う
        void MarkAll() { transformDirty = assetDirty = WRITE_COUNT; }
    };
}

#endif // _RENDER_DIRTY_H_
