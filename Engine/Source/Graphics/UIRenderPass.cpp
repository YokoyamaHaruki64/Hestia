/*=============================================================================

 File   : UIRenderPass.cpp
 Desc   : UI Renderer の Command を Priority 順で記録する。

------------------------------------------------------------------------------

 Date   : 2026/12/07
 Author : Yokoyama Haruki

===============================================================================*/

#include "pch.h"
#include "Graphics/UIRenderPass.h"

#include <algorithm>
#include <cstring>

#include "Asset/MaterialShader.h"
#include "Graphics/DX12Frames.h"
#include "Graphics/DX12Pipelines.h"
#include "Graphics/DX12Resources.h"
#include "Graphics/DX12Support.h"

namespace Hestia
{
    namespace
    {
        struct ImageConstants
        {
            Matrix4x4_SIMD m_world;
            std::array<ColorVertex, 4> m_colors;
        };
    }

    void UIRenderPass::Build(std::span<DrawCommand> commands, std::span<const RenderItem> items,
        std::span<const RenderObjectData> objects)
    {
        // Priority を符号付き整数順に比較できるキーへ変換する
        for (auto& command : commands)
        {
            const auto& item = items[command.m_renderItemIndex];
            const auto& object = objects[item.m_objectIndex];
            const auto& context = *static_cast<const UIRenderContext*>(object.m_context);
            const auto priority = static_cast<std::uint32_t>(context.priority) ^ 0x80000000u;
            command.m_sortKey = static_cast<SortKey>(priority) << 32;
        }
    }

    void UIRenderPass::Sort(std::span<DrawCommand> commands, std::span<const RenderItem>)
    {
        // 同じ Priority は Submit 順と Shader Pass 順を保つ
        std::ranges::stable_sort(commands, {}, &DrawCommand::m_sortKey);
    }

    void UIRenderPass::Record(std::span<const DrawCommand> commands,
        const RenderPassRecordContext& context)
    {
        if (!context.m_renderUI)
            return;

        auto& frames = context.m_frames;
        auto* commandList = frames.GetCommandList();
        Matrix4x4_SIMD lastProjection;
        D3D12_GPU_VIRTUAL_ADDRESS cameraAddress = 0;

        for (const auto& command : commands)
        {
            const auto& item = context.m_renderItems[command.m_renderItemIndex];
            const auto& object = context.m_renderObjects[item.m_objectIndex];
            const auto& ui = *static_cast<const UIRenderContext*>(object.m_context);
            const auto& pass = *command.m_shaderPass;
            if (pass.m_info.m_renderType != RenderType::Forward)
                continue;

            // Canvas の投影が変わったときだけ UI 用の Camera 定数を更新する
            if (cameraAddress == 0 || std::memcmp(&lastProjection, &ui.projection, sizeof(lastProjection)) != 0)
            {
                const CameraShaderConstants camera{ Matrix4x4_SIMD::Identity(), ui.projection, {} };
                cameraAddress = frames.UploadDrawData(context.m_device, std::as_bytes(std::span(&camera, 1)));
                if (cameraAddress == 0)
                    continue;
                lastProjection = ui.projection;
                commandList->SetGraphicsRootConstantBufferView(
                    static_cast<UINT>(DX12RootParameterIndex::CameraCBV), cameraAddress);
            }

            // Material 定数と Draw 固有の MainImage インデックスを渡す
            if (!frames.BindMaterial(context.m_device, *item.m_material))
                continue;

            const auto mainImageIndex = context.m_resources.ResolveTextureIndex(
                ui.mainImage, context.m_resources.WhiteTexture());
            commandList->SetGraphicsRoot32BitConstant(
                static_cast<UINT>(DX12RootParameterIndex::DrawConstants), mainImageIndex, 0);

            // World 行列と色を通常の PerObject と Color Stream に接続する
            ImageConstants constants{ object.m_worldMatrix, {} };
            constants.m_colors.fill(ColorVertex{{
                object.m_instanceColor.x, object.m_instanceColor.y, object.m_instanceColor.z, object.m_instanceColor.w
            }});
            const auto address = frames.UploadDrawData(context.m_device, std::as_bytes(std::span(&constants, 1)));
            if (address == 0)
                continue;

            commandList->SetGraphicsRootConstantBufferView(
                static_cast<UINT>(DX12RootParameterIndex::PerObjectCBV), address);
            if (item.m_shader->IsInstancing())
                commandList->SetGraphicsRootShaderResourceView(
                    static_cast<UINT>(DX12RootParameterIndex::InstancesSRV), address);

            std::array<D3D12_VERTEX_BUFFER_VIEW, static_cast<std::size_t>(VertexStream::Count)> views{};
            for (const auto stream : pass.m_pipeline.m_requiredVertexStreams)
                views[static_cast<std::size_t>(stream)] = context.m_resources.GetVertexBuffer(*item.m_mesh, stream).m_view;
            views[static_cast<std::size_t>(VertexStream::Color)] = {
                address + offsetof(ImageConstants, m_colors), sizeof(constants.m_colors), sizeof(ColorVertex) };

            auto topology = D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
            if (pass.m_pipeline.m_topology == PrimitiveTopologyType::Line)
                topology = D3D_PRIMITIVE_TOPOLOGY_LINELIST;
            else if (pass.m_pipeline.m_topology == PrimitiveTopologyType::Point)
                topology = D3D_PRIMITIVE_TOPOLOGY_POINTLIST;

            const auto& subMesh = item.m_mesh->m_subMeshes[item.m_subMeshIndex];
            auto* pipeline = context.m_pipelines.GetMaterialPipeline(context.m_device, pass);
            if (pipeline == nullptr)
                continue;

            commandList->SetPipelineState(pipeline);
            commandList->IASetPrimitiveTopology(topology);
            commandList->IASetVertexBuffers(0, static_cast<UINT>(views.size()), views.data());
            commandList->IASetIndexBuffer(&item.m_mesh->m_indexView);
            commandList->DrawIndexedInstanced(
                subMesh.m_indexCount, 1, subMesh.m_firstIndex, 0, 0);
        }
    }
}
