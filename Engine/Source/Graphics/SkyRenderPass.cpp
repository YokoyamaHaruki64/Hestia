/*=============================================================================

 File   : SkyRenderPass.cpp
 Desc   : 全画面 Sky の Shader と Draw を記録する。

------------------------------------------------------------------------------

 Date   : 2026/12/07
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Graphics/SkyRenderPass.h"

#include "Asset/AssetSystem.h"
#include "Asset/Material.h"
#include "Asset/MaterialShader.h"
#include "Graphics/DX12Frames.h"
#include "Graphics/DX12Pipelines.h"
#include "Graphics/IRenderPass.h"
#include "Scene/SceneSystem.h"

namespace Hestia
{
    void SkyRenderPass::Record(const RenderPassRecordContext& context)
    {
        // SkyTextureを使わないShaderも描けるよう、描画の可否はMaterialから判断する
        if (context.m_cameraClearMode != CameraClearMode::Sky)
            return;

        // Scene がロードした Material を現在の設定から取得する
        const auto* material = AssetSystem::GetLoaded<Material>(SceneSystem::GetSettings().m_skyMaterial);
        const auto* shader = material ? material->GetShader() : nullptr;
        if (!shader || shader->GetPasses().empty() || shader->IsInstancing())
            return;

        // 全画面三角形を記録するPassでは、メッシュ入力を要求するPipelineを使えない
        const auto& pass = shader->GetPasses().front();
        const auto& desc = pass.m_pipeline;
        if (pass.m_info.m_renderType != RenderType::Forward ||
            !desc.m_requiredVertexStreams.empty() || desc.m_topology != PrimitiveTopologyType::Triangle)
            return;

        auto* pipeline = context.m_pipelines.GetMaterialPipeline(context.m_device, pass);
        if (!pipeline || !context.m_frames.BindMaterial(
                context.m_device, context.m_resources, context.m_descriptors, *material))
            return;

        // Full-screen triangle は SV_VertexID で生成し、最遠深度で不透明物の後ろへ置く
        auto* commandList = context.m_frames.GetCommandList();
        commandList->SetPipelineState(pipeline);
        commandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        commandList->DrawInstanced(3, 1, 0, 0);
    }
}
