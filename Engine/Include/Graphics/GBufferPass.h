/*=============================================================================

 File   : GBufferPass.h
 Desc   : 不透明な物の材質をGBufferへ書く描画パス

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _G_BUFFER_PASS_H_
#define _G_BUFFER_PASS_H_

#include "Graphics/IRenderPass.h"
#include <vector>

namespace Hestia
{
    /// @brief カメラから見える不透明な物の材質と動きを GBuffer へ書く
    class GBufferPass final : public IRenderPass
    {
    public:
        GBufferPass();

        void Prepare(const PassExecuteContext& context) override { m_drawLists.resize(context.views.size()); }
        void Execute(const PassExecuteContext& context, std::uint32_t viewIndex, const GraphPass& node,
            PassOutput& output) override;

    private:
        std::vector<DrawList> m_drawLists;              // ビューの添字で引く
    };
}

#endif // _G_BUFFER_PASS_H_
