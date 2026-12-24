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

        void Prepare(const PassExecuteContext& context) override { m_views.resize(context.views.size()); }

        /// @brief Build → Sort → Record の順に処理する。分け方は ForwardRenderPass と同じ
        void Execute(const PassExecuteContext& context, std::uint32_t viewIndex, const GraphPass& node,
            PassOutput& output) override;

    private:
        // ビューごとの作業データ。同じパスの別ビューと共有しない
        struct PerView
        {
            VisibleSet visible;
            std::vector<VisibleSet> parts;              // 範囲カリングの範囲ごとの収集先
            std::vector<DrawCommand> sortScratch;       // 基数ソートの振り分け先
            std::vector<DrawBatch> batches;
        };

        std::vector<PerView> m_views;                   // ビューの添字で引く。容量はフレームをまたいで残す
    };
}

#endif // _G_BUFFER_PASS_H_
