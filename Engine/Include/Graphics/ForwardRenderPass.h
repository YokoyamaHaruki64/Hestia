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
    /// @brief Forward の描画をソートし、不透明描画、Sky、透明描画の順に記録する
    class ForwardRenderPass final
    {
    public:
        void Build(std::span<DrawCommand> commands, std::span<const RenderItem> items);
        void Sort(std::span<DrawCommand> commands, std::span<const RenderItem> items);
        void Record(std::span<const DrawCommand> commands, const RenderPassRecordContext& context);

    private:
        // 確定済みバッチごとに PSO・Material・インスタンスを設定して描画を記録する
        void RecordBatches(std::span<const DrawCommand> commands, std::span<const DrawBatch> batches,
            const RenderPassRecordContext& context);

        std::vector<DrawBatch> m_batches;               // Sort で確定し、同じビューの Record まで保持する
        std::size_t m_firstTransparentBatch = 0;        // Sky の後に描く最初のバッチ。これより前は RenderQueue 2500 以下
    };
}

#endif // _FORWARD_RENDER_PASS_H_
