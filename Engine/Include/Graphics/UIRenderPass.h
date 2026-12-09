/*=============================================================================

 File   : UIRenderPass.h
 Desc   : Gameビューの矩形UIを記録する描画パス

------------------------------------------------------------------------------

 Date   : 2026/12/07
 Author : Yokoyama Haruki

===============================================================================*/

#ifndef _UI_RENDER_PASS_H_
#define _UI_RENDER_PASS_H_

#include "Graphics/IRenderPass.h"

namespace Hestia
{
    class UIRenderPass final : public IRenderPass
    {
    public:
        void Build(std::span<DrawCommand> commands, std::span<const RenderItem> items,
            std::span<const RenderObjectData> objects) override;
        void Sort(std::span<DrawCommand> commands, std::span<const RenderItem> items) override;
        void Record(std::span<const DrawCommand> commands, const RenderPassRecordContext& context) override;
    };
}

#endif // _UI_RENDER_PASS_H_
