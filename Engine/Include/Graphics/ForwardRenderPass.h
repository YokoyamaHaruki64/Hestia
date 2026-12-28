/*=============================================================================

 File   : ForwardRenderPass.h
 Desc   : Forward描画の展開、ソート、CommandList記録を管理する

------------------------------------------------------------------------------

 Date   : 2026/11/07
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _FORWARD_RENDER_PASS_H_
#define _FORWARD_RENDER_PASS_H_

#include "Graphics/IRenderPass.h"
#include <vector>

namespace Hestia
{
    /// @brief カメラから見える物体を集めてソートし、不透明描画、背景、透明描画の順に記録する
    class ForwardRenderPass final : public IRenderPass
    {
    public:
        ForwardRenderPass();

        void Prepare(const PassExecuteContext& context) override { m_drawLists.resize(context.views.size()); }
        void Execute(const PassExecuteContext& context, std::uint32_t viewIndex, const GraphPass& node,
            PassOutput& output) override;

    private:
        // ビューの背景 Material を、不透明物と透明物の間に描くリストを足す
        // @return 背景を記録した: true
        static bool RecordBackground(const PassExecuteContext& context, const RenderView& view,
            const GraphPass& node, PassOutput& output);

        std::vector<DrawList> m_drawLists;              // ビューの添字で引く
    };
}

#endif // _FORWARD_RENDER_PASS_H_
