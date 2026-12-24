/*=============================================================================

 File   : RenderPipeline.cpp
 Desc   : エンジンの Pass と .scrsh の Pass を実行順に並べる。

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Graphics/RenderPipeline.h"

#include "Asset/ScreenEffect.h"
#include "Graphics/ComputePass.h"
#include "Graphics/ForwardRenderPass.h"
#include "Graphics/GBufferPass.h"
#include "Graphics/LightingPass.h"
#include "Graphics/ShadowPass.h"
#include "Graphics/UIRenderPass.h"

#include <algorithm>

namespace Hestia
{
    RenderPipeline::RenderPipeline() = default;
    RenderPipeline::~RenderPipeline() = default;

    void RenderPipeline::Initialize()
    {
        // この並びがそのまま実行順になる
        m_passes.push_back(std::make_unique<ShadowPass>());
        m_passes.push_back(std::make_unique<GBufferPass>());
        m_lightingPosition = m_passes.size();
        m_passes.push_back(std::make_unique<LightingPass>());
        m_passes.push_back(std::make_unique<ForwardRenderPass>());
        m_postProcessPosition = m_passes.size();
        m_passes.push_back(std::make_unique<UIRenderPass>());
    }

    void RenderPipeline::Finalize()
    {
        m_passes.clear();
        m_effects.clear();
    }

    void RenderPipeline::RegisterScreenEffect(const ScreenEffect& effect)
    {
        // Lighting が読むものを 1 つでも書く効果は、全体を Lighting の前に置く
        const auto& lightingUses = m_passes[m_lightingPosition]->GetDesc().uses;
        const bool beforeLighting = std::ranges::any_of(effect.passes, [&](const ScreenEffectPass& pass)
        {
            return std::ranges::any_of(lightingUses, [&](const TextureUse& use)
            {
                return use.access == TextureAccess::Read && std::ranges::contains(pass.outputs, use.texture);
            });
        });
        auto& [position, passes] = m_effects[&effect];
        position = beforeLighting ? m_lightingPosition : m_postProcessPosition;

        const auto category = beforeLighting ? GpuBreakdownCategory::PreLighting : GpuBreakdownCategory::PostProcess;
        for (const auto& pass : effect.passes)
        {
            std::vector<TextureUse> uses;
            for (const auto input : pass.inputs)
                uses.push_back({ input, TextureAccess::Read });
            for (const auto output : pass.outputs)
                uses.push_back({ output, TextureAccess::Write });
            passes.push_back(ComputePass({ pass.name, std::move(uses), category }, pass.computeShader));
        }
    }

    void RenderPipeline::Prepare(const PassExecuteContext& context)
    {
        for (const auto& pass : m_passes)
            pass->Prepare(context);
    }

    void RenderPipeline::AddPasses(RenderGraph& graph, const RenderView& view, const RenderSettings& settings)
    {
        for (std::size_t index = 0; index < m_passes.size(); ++index)
        {
            // .scrsh の効果は中の Pass に展開し、同じ位置のものは設定の並びの順で差し込む
            for (const auto& draw : settings.effects)
            {
                auto& effect = m_effects.at(draw.effect);
                if (effect.position != index)
                    continue;
                for (auto& pass : effect.passes)
                    graph.Add(pass, draw.enabled, &draw.properties);
            }

            // ビューが使わない Pass は、テクスチャも要らないので並べない
            const auto feature = m_passes[index]->GetDesc().feature;
            if ((feature == RenderFeature::Shadow && !view.drawsShadow) || (feature == RenderFeature::UI && !view.renderUI))
                continue;
            graph.Add(*m_passes[index]);
        }
    }
}
