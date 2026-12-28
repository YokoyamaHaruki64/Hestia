/*=============================================================================

 File   : DX12CommandRecorder.cpp
 Desc   : 借りた CommandList へ、描画に要る接続と命令を記録する。

------------------------------------------------------------------------------

 Date   : 2026/12/28
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Graphics/DX12CommandRecorder.h"

#include "Asset/MaterialShader.h"
#include "Graphics/DX12Frames.h"
#include "Graphics/DX12Resources.h"
#include "Graphics/IRenderPass.h"
#include "Graphics/RenderWorld.h"
#include <algorithm>
#include <cstring>

namespace Hestia
{
    void DX12CommandRecorder::BindView(D3D12_GPU_VIRTUAL_ADDRESS camera, D3D12_GPU_VIRTUAL_ADDRESS light,
        D3D12_GPU_VIRTUAL_ADDRESS textures)
    {
        m_commandList->SetGraphicsRootConstantBufferView(DX12RootParameterIndex::CameraCBV, camera);
        m_commandList->SetGraphicsRootConstantBufferView(DX12RootParameterIndex::LightCBV, light);
        m_commandList->SetGraphicsRootConstantBufferView(DX12RootParameterIndex::TexturesCBV, textures);
    }

    void DX12CommandRecorder::BindComputeView(D3D12_GPU_VIRTUAL_ADDRESS camera, D3D12_GPU_VIRTUAL_ADDRESS light,
        D3D12_GPU_VIRTUAL_ADDRESS textures)
    {
        m_commandList->SetComputeRootConstantBufferView(DX12RootParameterIndex::CameraCBV, camera);
        m_commandList->SetComputeRootConstantBufferView(DX12RootParameterIndex::LightCBV, light);
        m_commandList->SetComputeRootConstantBufferView(DX12RootParameterIndex::TexturesCBV, textures);
    }

    void DX12CommandRecorder::BindCamera(D3D12_GPU_VIRTUAL_ADDRESS address)
    {
        m_commandList->SetGraphicsRootConstantBufferView(DX12RootParameterIndex::CameraCBV, address);
    }

    bool DX12CommandRecorder::BindMaterial(const DXMaterial& material)
    {
        // 記録中は Frame Setup で転送済みの番地を引くだけにする
        const auto address = m_frames->FindMaterial(material);
        if (address == 0)
            return false;

        // SRV インデックスを含む定数を全 Pass で同じ Root CBV から読む
        m_commandList->SetGraphicsRootConstantBufferView(DX12RootParameterIndex::PerMaterialCBV, address);
        return true;
    }

    void DX12CommandRecorder::BindInstances(const InstanceLayout& layout,
        std::span<const DrawCommand> commands, std::span<const RenderItem> items)
    {
        // 一時バッファを介さず Upload ページへ直接書き込み、0 埋めと二重コピーを省く
        const auto stride = layout.stride;
        auto [destination, address] = Allocate(stride * commands.size());

        // インスタンス用フィールドがない Shader には World 行列だけを並べる
        if (layout.fields.empty())
        {
            for (const auto& command : commands)
            {
                std::memcpy(destination, items[command.renderItemIndex].world, sizeof(Matrix4x4_SIMD));
                destination += stride;
            }
        }
        else
        {
            // Write-Combined メモリへの重複書き込みを避けるため、可視 Dynamic のパックだけ作業領域を通す
            alignas(16) std::byte stackStaging[256];
            std::vector<std::byte> heapStaging;
            std::byte* staging = stackStaging;
            if (stride > sizeof(stackStaging))
            {
                heapStaging.resize(stride);
                staging = heapStaging.data();
            }

            const std::size_t tailSize = stride > sizeof(Matrix4x4_SIMD) ? stride - sizeof(Matrix4x4_SIMD) : 0;
            for (const auto& command : commands)
            {
                // Static はパック済み、Dynamic の上書きは作業領域でパックしてから転送する
                const auto& item = items[command.renderItemIndex];
                if (item.packedInstance)
                    std::memcpy(destination, item.packedInstance, stride);
                else if (!item.overrides.empty())
                {
                    RenderWorld::PackInstance(staging, layout, *item.world, item.overrides);
                    std::memcpy(destination, staging, stride);
                }
                else
                {
                    // 上書きなしは行列の後ろへ既定値テンプレートの残りを写す
                    std::memcpy(destination, item.world, sizeof(Matrix4x4_SIMD));
                    if (tailSize > 0)
                        std::memcpy(destination + sizeof(Matrix4x4_SIMD),
                            layout.defaultTemplate.data() + sizeof(Matrix4x4_SIMD), tailSize);
                }
                destination += stride;
            }
        }

        // 書き込んだインスタンス列を Root SRV として接続する
        m_commandList->SetGraphicsRootShaderResourceView(DX12RootParameterIndex::InstancesSRV, address);
    }

    void DX12CommandRecorder::BindPreviousWorlds(std::span<const DrawCommand> commands, std::span<const RenderItem> items)
    {
        // インスタンスの幅は行列以上なので、BindInstances に渡せる件数なら必ず 1 ページに収まる
        auto [destination, address] = Allocate(sizeof(Matrix4x4_SIMD) * commands.size());
        for (const auto& command : commands)
        {
            std::memcpy(destination, items[command.renderItemIndex].previousWorld, sizeof(Matrix4x4_SIMD));
            destination += sizeof(Matrix4x4_SIMD);
        }
        m_commandList->SetGraphicsRootShaderResourceView(DX12RootParameterIndex::PreviousWorldsSRV, address);
    }

    void DX12CommandRecorder::DrawMesh(const DX12Resources& resources, const DXMesh& mesh, const SubMesh& range,
        PrimitiveTopologyType topology, std::span<const VertexStream> streams, UINT instanceCount)
    {
        // Mesh に必要な Stream がない場合は共通バッファで補う
        std::array<D3D12_VERTEX_BUFFER_VIEW, static_cast<std::size_t>(VertexStream::Count)> views{};
        for (const auto stream : streams)
            views[static_cast<std::size_t>(stream)] = resources.GetVertexBuffer(mesh, stream).view;

        // Shader Pass のトポロジで SubMesh の範囲を描画する
        m_commandList->IASetPrimitiveTopology(ToPrimitiveTopology(topology));
        m_commandList->IASetVertexBuffers(0, static_cast<UINT>(views.size()), views.data());
        m_commandList->IASetIndexBuffer(&mesh.indexView);
        m_commandList->DrawIndexedInstanced(range.indexCount, instanceCount, range.firstIndex, 0, 0);
    }

    ID3D12CommandList* DX12CommandRecorder::Close()
    {
        CheckDX12Result(m_commandList->Close(), "Failed to close a frame command list.");
        return m_commandList;
    }

    D3D_PRIMITIVE_TOPOLOGY DX12CommandRecorder::ToPrimitiveTopology(PrimitiveTopologyType topology)
    {
        switch (topology)
        {
        case PrimitiveTopologyType::Line:  return D3D_PRIMITIVE_TOPOLOGY_LINELIST;
        case PrimitiveTopologyType::Point: return D3D_PRIMITIVE_TOPOLOGY_POINTLIST;
        default:                           return D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
        }
    }

    UploadAllocation DX12CommandRecorder::Allocate(std::size_t byteSize)
    {
        // ロックを取る回数を減らすため、足りないときだけまとめて予約し直す。残りは捨てる
        constexpr std::size_t BLOCK_SIZE = 64u << 10;
        const auto size = Align256(byteSize);
        if (size > m_blockRemaining)
        {
            m_blockRemaining = std::max(size, BLOCK_SIZE);
            m_block = m_frames->ReserveDrawData(m_blockRemaining);
        }

        // 末尾パディングをゼロクリアして切り出す
        const auto result = m_block;
        std::memset(result.mapped + byteSize, 0, size - byteSize);
        m_block = { result.mapped + size, result.address + size };
        m_blockRemaining -= size;
        return result;
    }
}
