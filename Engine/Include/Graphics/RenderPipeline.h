/*=============================================================================

 File   : RenderPipeline.h
 Desc   : 描画の Pass の並びを決める型を宣言する。

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _RENDER_PIPELINE_H_
#define _RENDER_PIPELINE_H_

#include "Graphics/IRenderPass.h"
#include "Graphics/RenderGraph.h"

#include <memory>
#include <vector>

namespace Hestia
{
    /// @brief どの Pass をどの順で実行するかを決める
    /// @note GPU 資源の作成、値の転送、バリア、記録は行わない。それらは DX12Backend と RenderGraph が受け持つ
    class RenderPipeline
    {
    public:
        /// @brief エンジンの Pass を実行順に作る
        void Initialize();
        void Finalize();

        /// @brief 全 Pass の準備をする。Frame Setup で 1 回呼ぶ
        void Prepare(const PassExecuteContext& context);

        /// @brief 1 ビュー分の Pass を実行順に足す
        void AddPasses(RenderGraph& graph, const RenderView& view);

    private:
        std::vector<std::unique_ptr<IRenderPass>> m_passes; // 並びがそのまま実行順になる
    };
}

#endif // _RENDER_PIPELINE_H_
