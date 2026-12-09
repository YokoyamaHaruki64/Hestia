/*=============================================================================

 File   : ForwardRenderPass.cpp
 Desc   : 描画提出から GPU の Draw を記録する。

------------------------------------------------------------------------------

 Date   : 2026/11/07
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Graphics/ForwardRenderPass.h"

#include "Graphics/DX12Frames.h"
#include "Graphics/DX12Resources.h"
#include "Graphics/DX12Pipelines.h"
#include "Graphics/DX12Support.h"
#include "Graphics/SkyRenderPass.h"
#include "Asset/Material.h"
#include "Asset/MaterialShader.h"
#include <algorithm>
#include <array>
#include <functional>

using namespace Hestia;

namespace
{
    constexpr unsigned int RENDER_QUEUE_SHIFT = 64 - 13;
    constexpr unsigned int MATERIAL_SHIFT = RENDER_QUEUE_SHIFT - 32;
    constexpr SortKey DRAW_STATE_MASK = (SortKey{1} << MATERIAL_SHIFT) - 1;
    static_assert(static_cast<unsigned int>(RenderQueue::Max) < (1u << 13));
}

void ForwardRenderPass::ClearFrame()
{
    m_batches.clear();
    m_firstTransparentBatch = 0;
}

void ForwardRenderPass::Build(std::span<DrawCommand> commands, std::span<const RenderItem> items,
    std::span<const UIRenderItem>)
{
    for (std::size_t index = 0; index < commands.size(); ++index)
    {
        // 上位13ビットには Queue を入れ、透明側は同じ Queue 内の提出順を保つ
        auto& command = commands[index];
        const auto& item = items[command.m_renderItemIndex];
        const auto queue = command.m_shaderPass->m_info.m_renderQueue;
        command.m_sortKey = static_cast<SortKey>(queue) << RENDER_QUEUE_SHIFT;
        if (queue > static_cast<std::uint16_t>(RenderQueue::GeometryLast))
        {
            command.m_sortKey |= index;
            continue;
        }

        // 不透明側は Material を優先し、Mesh・SubMesh・Pass の組をその下に並べる
        const auto materialIndex = item.m_material->GetHandle().m_index;
        const auto meshAddress = reinterpret_cast<std::uintptr_t>(item.m_mesh);
        const auto meshKey = (meshAddress >> 4) ^ (meshAddress >> 23);
        const auto passAddress = reinterpret_cast<std::uintptr_t>(command.m_shaderPass);
        const auto drawState = (meshKey * 31 + item.m_subMeshIndex) * 31 + (passAddress >> 3);
        command.m_sortKey |= (static_cast<SortKey>(materialIndex) << MATERIAL_SHIFT) | (drawState & DRAW_STATE_MASK);
    }
}

void ForwardRenderPass::Sort(std::span<DrawCommand> commands, std::span<const RenderItem> items)
{
    constexpr std::size_t maxInstancesPerDraw = 1024; // 連続Upload領域に収まる件数で分割
    m_batches.clear();
    m_firstTransparentBatch = 0;

    // Queue と Queue 内の優先順を一度に並べ替える
    std::ranges::sort(commands, [](const DrawCommand& left, const DrawCommand& right)
    {
        if (left.m_sortKey != right.m_sortKey)
            return left.m_sortKey < right.m_sortKey;
        if (left.m_renderItemIndex != right.m_renderItemIndex)
            return left.m_renderItemIndex < right.m_renderItemIndex;
        return std::less<>{}(left.m_shaderPass, right.m_shaderPass);
    });

    // Sky の前に描くバッチだけを数え、圧縮キーが一致しても実際の描画状態を確認する
    for (std::size_t next = 0; next < commands.size();)
    {
        const auto first = next++;
        const auto& draw = commands[first];
        const bool opaque = (draw.m_sortKey >> RENDER_QUEUE_SHIFT) <= static_cast<std::uint16_t>(RenderQueue::GeometryLast);
        if (opaque)
        {
            ++m_firstTransparentBatch;
            const auto& item = items[draw.m_renderItemIndex];
            if (item.m_shader->IsInstancing())
            {
                while (next < commands.size() && next - first < maxInstancesPerDraw)
                {
                    const auto& candidate = commands[next];
                    const auto& nextItem = items[candidate.m_renderItemIndex];
                    if (candidate.m_sortKey != draw.m_sortKey || candidate.m_shaderPass != draw.m_shaderPass ||
                        nextItem.m_material != item.m_material ||
                        nextItem.m_mesh != item.m_mesh || nextItem.m_subMeshIndex != item.m_subMeshIndex)
                        break;
                    ++next;
                }
            }
        }
        m_batches.push_back({ first, next - first });
    }
}

void ForwardRenderPass::Record(std::span<const DrawCommand> commands, std::span<const UIRenderItem>,
    const RenderPassRecordContext& context)
{
    // 不透明物で空を遮り、透明物は空を含む Color に重ねる
    const std::span<const DrawBatch> batches = m_batches;
    RecordBatches(commands, batches.first(m_firstTransparentBatch), context);
    SkyRenderPass::Record(context);
    RecordBatches(commands, batches.subspan(m_firstTransparentBatch), context);
}

void ForwardRenderPass::RecordBatches(std::span<const DrawCommand> commands, std::span<const DrawBatch> batches,
    const RenderPassRecordContext& context)
{
    auto& frames = context.m_frames;
    const auto& resources = context.m_resources;

    // 指定された範囲の確定済みバッチを順番に記録
    for (const auto& batch : batches)
    {
        // バッチ共通のPSOとMaterialを設定
        const auto& draw = commands[batch.m_first];
        const auto& item = context.m_renderItems[draw.m_renderItemIndex];
        const auto& pass = *draw.m_shaderPass;
        auto* pipeline = context.m_pipelines.GetMaterialPipeline(context.m_device, pass);
        if (!pipeline || !frames.BindMaterial(context.m_device, resources, context.m_descriptors, *item.m_material))
            continue;

        // 各InstanceのWorld行列と色を、SV_InstanceIDで参照する順に配置
        if (item.m_shader->IsInstancing())
        {
            m_instances.clear();
            m_instances.reserve(batch.m_count);
            for (const auto& command : commands.subspan(batch.m_first, batch.m_count))
            {
                const auto objectIndex = context.m_renderItems[command.m_renderItemIndex].m_objectIndex;
                const auto& data = context.m_renderObjects[objectIndex];
                m_instances.push_back({ data.m_worldMatrix, data.m_instanceColor });
            }
            const auto address = frames.UploadDrawData(context.m_device, std::as_bytes(std::span(m_instances)));
            if (address == 0)
                continue;
            frames.GetCommandList()->SetGraphicsRootShaderResourceView(
                static_cast<UINT>(DX12RootParameterIndex::InstancesSRV), address);
        }
        else
        {
            // 通常描画のWorld行列も、Fence完了まで保持するUploadページに配置
            const PerObjectConstants constants{ context.m_renderObjects[item.m_objectIndex].m_worldMatrix };
            const auto address = frames.UploadDrawData(context.m_device, std::as_bytes(std::span(&constants, 1)));
            if (address == 0)
                continue;
            frames.GetCommandList()->SetGraphicsRootConstantBufferView(
                static_cast<UINT>(DX12RootParameterIndex::PerObjectCBV), address);
        }
        frames.GetCommandList()->SetPipelineState(pipeline);

        // Pass のトポロジと Stream で SubMesh の範囲を描画
        auto topology = D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
        if (pass.m_pipeline.m_topology == PrimitiveTopologyType::Line)
            topology = D3D_PRIMITIVE_TOPOLOGY_LINELIST;
        else if (pass.m_pipeline.m_topology == PrimitiveTopologyType::Point)
            topology = D3D_PRIMITIVE_TOPOLOGY_POINTLIST;

        const auto& subMesh = item.m_mesh->m_subMeshes[item.m_subMeshIndex];
        DrawMesh(frames, resources, *item.m_mesh, subMesh, topology, pass.m_pipeline.m_requiredVertexStreams,
            static_cast<UINT>(batch.m_count));
    }
}

void ForwardRenderPass::DrawMesh(DX12Frames& frames, const DX12Resources& resources, const DXMesh& mesh, const SubMesh& range, D3D_PRIMITIVE_TOPOLOGY topology,
    std::span<const VertexStream> streams, UINT instanceCount)
{
    std::array<D3D12_VERTEX_BUFFER_VIEW, static_cast<size_t>(VertexStream::Count)> views{};

    // 要求された Stream のスロットだけを埋め、Mesh にないものは共通バッファで補う
    for (const VertexStream vertexStream : streams)
    {
        const auto i = static_cast<std::size_t>(vertexStream);
        views[i] = resources.GetVertexBuffer(mesh, vertexStream).m_view;
    }

    auto* commandList = frames.GetCommandList();
    commandList->IASetPrimitiveTopology(topology);
    commandList->IASetVertexBuffers(0, static_cast<UINT>(views.size()), views.data());
    commandList->IASetIndexBuffer(&mesh.m_indexView);
    commandList->DrawIndexedInstanced(range.m_indexCount, instanceCount, range.m_firstIndex, 0, 0);
}
