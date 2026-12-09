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
#include <tuple>

using namespace Hestia;

void ForwardRenderPass::ClearFrame()
{
    for (auto& phase : m_phaseDraws)
    {
        phase.m_commands.clear();
        phase.m_batches.clear();
    }
}

void ForwardRenderPass::Submit(RenderPhase phase, std::size_t itemIndex, std::size_t shaderPassIndex)
{
    static_assert(static_cast<std::size_t>(RenderPhase::Opaque) == 0 &&
        static_cast<std::size_t>(RenderPhase::Masked) == 1 &&
        static_cast<std::size_t>(RenderPhase::Transparent) == 2);
    m_phaseDraws[static_cast<std::size_t>(phase)].m_commands.push_back({ itemIndex, shaderPassIndex });
}

void ForwardRenderPass::Build(std::span<const RenderItem> items, std::span<const UIRenderItem>)
{
    // 提出順のまま描く Transparent を除き、描画状態を比較するキーを作る
    for (auto& phase : std::span(m_phaseDraws).first(static_cast<std::size_t>(RenderPhase::Transparent)))
    {
        for (auto& command : phase.m_commands)
        {
            const auto& item = items[command.m_renderItemIndex];
            command.m_sortKey = {
                reinterpret_cast<std::uintptr_t>(item.m_shader), command.m_shaderPassIndex,
                reinterpret_cast<std::uintptr_t>(item.m_material),
                reinterpret_cast<std::uintptr_t>(item.m_mesh), item.m_subMeshIndex,
            };
        }
    }
}

void ForwardRenderPass::Sort(std::span<const RenderItem> items)
{
    constexpr std::size_t maxInstancesPerDraw = 1024; // 連続Upload領域に収まる件数で分割
    for (std::size_t phaseIndex = 0; phaseIndex < m_phaseDraws.size(); ++phaseIndex)
    {
        // 透明物はブレンド順を維持し、OpaqueとMaskedだけをまとめる
        auto& phase = m_phaseDraws[phaseIndex];
        auto& commands = phase.m_commands;
        phase.m_batches.clear();
        const bool canReorder = phaseIndex != static_cast<std::size_t>(RenderPhase::Transparent);
        if (canReorder)
            std::ranges::sort(commands, [](const DrawCommand& left, const DrawCommand& right)
            {
                return std::tie(left.m_sortKey, left.m_renderItemIndex) <
                    std::tie(right.m_sortKey, right.m_renderItemIndex);
            });

        // キーが持つ描画状態の全識別値で比較し、同じ Draw にまとめられる範囲を確定する
        for (std::size_t next = 0; next < commands.size();)
        {
            const auto first = next++;
            const auto& draw = commands[first];
            if (canReorder && items[draw.m_renderItemIndex].m_shader->IsInstancing())
            {
                while (next < commands.size() && next - first < maxInstancesPerDraw)
                {
                    const auto& candidate = commands[next];
                    if (candidate.m_sortKey != draw.m_sortKey)
                        break;
                    ++next;
                }
            }
            phase.m_batches.push_back({ first, next - first });
        }
    }
}

void ForwardRenderPass::Record(std::span<const UIRenderItem>, const RenderPassRecordContext& context)
{
    // 不透明物で空を遮り、透明物は空を含む Color に重ねる
    constexpr auto firstTransparent = static_cast<std::size_t>(RenderPhase::Transparent);
    RecordPhaseRange(context, static_cast<std::size_t>(RenderPhase::Opaque), firstTransparent);
    SkyRenderPass::Record(context);
    RecordPhaseRange(context, firstTransparent, m_phaseDraws.size());
}

void ForwardRenderPass::RecordPhaseRange(const RenderPassRecordContext& context, std::size_t firstPhase,
    std::size_t phaseEnd)
{
    auto& frames = context.m_frames;
    const auto& resources = context.m_resources;

    // 指定された Phase 範囲の確定済みバッチを順番に記録
    for (std::size_t phaseIndex = firstPhase; phaseIndex < phaseEnd; ++phaseIndex)
    {
        const auto& phase = m_phaseDraws[phaseIndex];
        for (const auto& batch : phase.m_batches)
        {
            // バッチ共通のPSOとMaterialを設定
            const auto& draw = phase.m_commands[batch.m_first];
            const auto& item = context.m_renderItems[draw.m_renderItemIndex];
            const auto& pass = item.m_shader->GetPasses()[draw.m_shaderPassIndex];
            auto* pipeline = context.m_pipelines.GetMaterialPipeline(context.m_device, *item.m_shader, draw.m_shaderPassIndex);
            if (!pipeline || !frames.BindMaterial(context.m_device, resources, context.m_descriptors, *item.m_material))
                continue;

            // 各InstanceのWorld行列と色を、SV_InstanceIDで参照する順に配置
            if (item.m_shader->IsInstancing())
            {
                m_instances.clear();
                m_instances.reserve(batch.m_count);
                const auto commands = std::span(phase.m_commands).subspan(batch.m_first, batch.m_count);
                for (const auto& command : commands)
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
