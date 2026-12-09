/*=============================================================================

 File   : SkyRenderPass.h
 Desc   : Camera 背景用の Sky 描画を記録する。

------------------------------------------------------------------------------

 Date   : 2026/12/07
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _SKY_RENDER_PASS_H_
#define _SKY_RENDER_PASS_H_

namespace Hestia
{
    struct RenderPassRecordContext;

    /// @brief Forward の背景描画として、Sky モードのビューへ全画面 Sky を記録する
    class SkyRenderPass
    {
    public:
        static void Record(const RenderPassRecordContext& context);
    };
}

#endif // _SKY_RENDER_PASS_H_
