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
#include "Asset/MaterialShader.h"
#include "Graphics/DX12Frames.h"
#include "Graphics/DX12Pipelines.h"
#include "Graphics/DX12Resources.h"
#include "Graphics/DX12Support.h"

namespace Hestia
{
    void SkyRenderPass::Record(std::span<const RenderData>, std::span<const UIRenderItem>,
        const RenderPassRecordContext& context)
    {
        // ClearColor や解決できない GPU Texture はクリア色をそのまま背景に残す
        if (context.m_cameraClearMode != CameraClearMode::SkyTexture ||
            !context.m_resources.GetTexture(context.m_skyTexture))
            return;

        // standalone Backend では AssetSystem を使わないため、実際に空を描く時だけロードする
        if (!m_shaderLoadAttempted)
        {
            m_shader = AssetSystem::Load<MaterialShader>("Shaders/MatShaders/Sky.matsh");
            m_shaderLoadAttempted = true;
        }
        if (!m_shader.IsValid())
            return;

        const auto* shader = AssetSystem::Get(m_shader);
        if (!shader)
            return;

        auto* pipeline = context.m_pipelines.GetMaterialPipeline(context.m_device, *shader, 0);
        if (!pipeline)
            return;

        // Full-screen triangle は SV_VertexID で生成し、最遠深度で不透明物の後ろへ置く
        auto* commandList = context.m_frames.GetCommandList();
        commandList->SetPipelineState(pipeline);
        commandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        commandList->DrawInstanced(3, 1, 0, 0);
    }
}
