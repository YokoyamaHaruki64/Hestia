/*=============================================================================

 File   : RenderPipeline.cpp
 Desc   : エンジンの Pass を実行順に並べる。

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Graphics/RenderPipeline.h"

#include "Graphics/ForwardRenderPass.h"
#include "Graphics/ShadowPass.h"
#include "Graphics/UIRenderPass.h"

namespace Hestia
{
    void RenderPipeline::Initialize()
    {
        // この並びがそのまま実行順になる
        m_passes.push_back(std::make_unique<ShadowPass>());
        m_passes.push_back(std::make_unique<ForwardRenderPass>());
        m_passes.push_back(std::make_unique<UIRenderPass>());
    }

    void RenderPipeline::Finalize()
    {
        m_passes.clear();
    }

    void RenderPipeline::Prepare(const PassExecuteContext& context)
    {
        for (const auto& pass : m_passes)
            pass->Prepare(context);
    }

    void RenderPipeline::AddPasses(RenderGraph& graph, const RenderView& view)
    {
        for (const auto& pass : m_passes)
        {
            // ビューが使わない Pass は、テクスチャも要らないので並べない
            const auto feature = pass->GetDesc().feature;
            if ((feature == RenderFeature::Shadow && !view.drawsShadow) || (feature == RenderFeature::UI && !view.renderUI))
                continue;
            graph.Add(*pass);
        }
    }
}
