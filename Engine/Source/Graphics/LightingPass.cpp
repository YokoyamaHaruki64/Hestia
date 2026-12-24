/*=============================================================================

 File   : LightingPass.cpp
 Desc   : ShadingModel ごとの CS で、GBuffer から光を計算する。

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Graphics/LightingPass.h"

#include "Asset/LightingShader.h"
#include "Graphics/DX12Pipelines.h"
#include "Graphics/RenderPassUtility.h"

namespace Hestia
{
    using enum TextureAccess;
    using namespace ViewTextureId;

    // ここで読む名前へ書く .scrsh は、RenderPipeline がこの Pass の前に並べる
    LightingPass::LightingPass() : IRenderPass({ "Lighting", { { GBuffer0, Read }, { GBuffer1, Read }, { GBuffer2, Read },
        { GBuffer3, Read }, { MaterialMetadata, Read }, { SceneDepth, Read }, { ShadowMap, Read },
        { IndirectDiffuse, Read }, { IndirectSpecular, Read }, { SceneColor, Write } }, GpuBreakdownCategory::Lighting })
    {
    }

    void LightingPass::Execute(const PassExecuteContext& context, std::uint32_t viewIndex, const GraphPass& node,
        PassOutput& output)
    {
        const auto start = ProfileClock::now();
        const auto& view = context.views[viewIndex];
        const auto& target = node.textures.back();
        auto& recorder = output.GetRecorder(context.frames);
        auto* commandList = recorder.GetCommandList();
        recorder.BindComputeView(view.cameraAddress, view.lightAddress, node.textureTable);

        for (std::uint32_t model = 1; model < context.shadingModels.size(); ++model)
        {
            const auto& shadingModel = context.shadingModels[model];
            if (!shadingModel.shader)
                continue;
            if (shadingModel.address != 0)
                commandList->SetComputeRootConstantBufferView(
                    static_cast<UINT>(DX12RootParameterIndex::ShadingModelCBV), shadingModel.address);
            RecordDispatch(commandList, context.pipelines.FindComputePipeline(shadingModel.shader->computeShader),
                std::array{ target.image->uav, model }, view.textures->GetSize(target.id));
        }
        output.times[static_cast<std::size_t>(RenderPassStage::Record)] += ElapsedMs(start);
    }
}
