/*=============================================================================

 File   : ComputePass.cpp
 Desc   : 画面の大きさのCompute Shaderを実行する描画パス

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Graphics/ComputePass.h"

#include "Graphics/DX12Pipelines.h"
#include "Graphics/DX12Resources.h"
#include "Graphics/RenderPassUtility.h"

namespace Hestia
{
    void ComputePass::Execute(const PassExecuteContext& context, std::uint32_t viewIndex, const GraphPass& node,
        PassOutput& output)
    {
        // 書き込み先の UAV の番号だけを宣言の順に渡す。読む画像はシェーダーが名前の番号で引く
        const auto start = ProfileClock::now();
        const auto& view = context.views[viewIndex];
        std::array<std::uint32_t, MAX_OUTPUTS> outputs{};
        std::size_t count = 0;
        for (const auto& texture : node.textures)
        {
            if (texture.access == TextureAccess::Write)
                outputs[count++] = texture.image->uav;
        }

        // バリアを記録したリストへ続けて記録する。書き込み先はどれも同じ大きさ
        auto& recorder = output.GetRecorder(context.frames);
        auto* commandList = recorder.GetCommandList();
        recorder.BindComputeView(view.cameraAddress, view.lightAddress, node.textureTable);
        if (node.properties && !node.properties->constants.empty())
            commandList->SetComputeRootConstantBufferView(static_cast<UINT>(DX12RootParameterIndex::PerMaterialCBV),
                recorder.Upload(context.resources.ResolveConstants(*node.properties)));
        RecordDispatch(commandList, context.pipelines.FindComputePipeline(*m_shader), std::span(outputs).first(count),
            view.textures->GetSize(node.textures.back().id));
        output.times[static_cast<std::size_t>(RenderPassStage::Record)] += ElapsedMs(start);
    }
}
