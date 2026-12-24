/*=============================================================================

 File   : ViewTextures.cpp
 Desc   : ビューごとのテクスチャの実体の作成と、名前が今指す画像の切り替えを実装する。

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Graphics/ViewTextures.h"

#include "D3DX12/d3dx12.h"
#include "Graphics/DX12Descriptors.h"
#include "Graphics/DX12Support.h"
#include "Log/Logger.h"
#include "Utility/Include/StringUtils.h"

#include <algorithm>

namespace Hestia
{
    void ViewTextures::SetSize(int width, int height)
    {
        m_viewport = { 0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height), 0.0f, 1.0f };
        m_scissor = { 0, 0, width, height };
        m_sizeChanged = true;

        // 大きさの違う古い画像を表示やコピーに使わせない
        for (auto& name : m_names)
            name.current = NO_IMAGE;
    }

    void ViewTextures::Recreate(ID3D12Device* device, DX12Descriptors& descriptors, const TextureUsages& usages)
    {
        // Descriptor の場所は最初の 1 回だけ確保し、以降は同じ番号へ上書きする
        if (m_descriptorStart == UINT32_MAX)
            m_descriptorStart = descriptors.AllocateRange(MAX_IMAGES * 2);

        // 新しい資源と同時に持って VRAM の山を作らないよう、古い資源を先に全部手放す
        for (auto& image : m_images)
            image.resource.Reset();
        m_usages = usages;
        m_sizeChanged = false;
        m_lastFrame = 0;

        std::uint32_t count = 0;
        for (TextureId id = 0; id < MAX_VIEW_TEXTURES; ++id)
        {
            m_names[id] = { .offset = count };
            count += usages[id].imageCount;
        }
        if (count > MAX_IMAGES)
            Logger::Fatal("Exceeded the maximum number of images in one view");

        // RTV と DSV の位置を使い回すため、入れ物は減らさない
        if (m_images.size() < count)
            m_images.resize(count);
        for (TextureId id = 0; id < MAX_VIEW_TEXTURES; ++id)
        {
            for (std::uint32_t index = 0; index < usages[id].imageCount; ++index)
                CreateImage(device, descriptors, id, m_images[m_names[id].offset + index]);
        }
    }

    void ViewTextures::CreateImage(ID3D12Device* device, DX12Descriptors& descriptors, TextureId id, ViewImage& image)
    {
        const auto& desc = TextureCatalog::Get(id);
        const auto& usage = m_usages[id];
        const auto [width, height] = GetSize(id);

        // 使い方に合わせたフラグと、最適なクリア値を決める
        auto flags = D3D12_RESOURCE_FLAG_NONE;
        if (usage.renderTarget)
            flags |= D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        if (usage.depth)
            flags |= D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
        if (usage.unordered)
            flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        const CD3DX12_CLEAR_VALUE colorClear(desc.rtv, desc.clearColor.data());
        const CD3DX12_CLEAR_VALUE depthClear(desc.dsv, 1.0f, 0);
        const auto* clear = usage.depth ? &depthClear : usage.renderTarget ? &colorClear : nullptr;

        const CD3DX12_HEAP_PROPERTIES heap(D3D12_HEAP_TYPE_DEFAULT);
        const auto resourceDesc = CD3DX12_RESOURCE_DESC::Tex2D(desc.format, width, height, desc.arraySize, 1, 1, 0, flags);
        image.state = D3D12_RESOURCE_STATE_COMMON;
        CheckDX12Result(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &resourceDesc, image.state, clear,
            IID_PPV_ARGS(image.resource.ReleaseAndGetAddressOf())), "Failed to create view texture " + desc.name + ".");
        image.resource->SetName(PathFromUtf8(desc.name).c_str());

        // Descriptor の番号は、画像の並びの位置で決まる
        const bool isArray = desc.arraySize > 1;
        const auto slot = static_cast<std::uint32_t>(&image - m_images.data());
        image.srv = m_descriptorStart + slot;
        image.uav = m_descriptorStart + MAX_IMAGES + slot;
        D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format = desc.srv;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.ViewDimension = isArray ? D3D12_SRV_DIMENSION_TEXTURE2DARRAY : D3D12_SRV_DIMENSION_TEXTURE2D;
        if (isArray)
            srv.Texture2DArray = { .MipLevels = 1, .ArraySize = desc.arraySize };
        else
            srv.Texture2D.MipLevels = 1;
        descriptors.WriteShaderResourceView(device, image.resource.Get(), image.srv, srv);

        if (usage.unordered)
        {
            D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
            uav.Format = desc.uav;
            uav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
            descriptors.WriteUnorderedAccessView(device, image.resource.Get(), image.uav, uav);
        }

        if (usage.renderTarget)
        {
            D3D12_RENDER_TARGET_VIEW_DESC rtv{};
            rtv.Format = desc.rtv;
            rtv.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
            descriptors.CreateRenderTargetView(device, image.resource.Get(), image.rtv, &rtv);
        }

        // 深度は 1 枚ずつ書けるよう、配列の要素ごとに DSV を作る
        for (UINT slice = 0; usage.depth && slice < desc.arraySize; ++slice)
        {
            D3D12_DEPTH_STENCIL_VIEW_DESC dsv{};
            dsv.Format = desc.dsv;
            dsv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2DARRAY;
            dsv.Texture2DArray = { .FirstArraySlice = slice, .ArraySize = 1 };
            descriptors.CreateDepthStencilView(device, image.resource.Get(), image.dsvs[slice], &dsv);
        }
    }

    void ViewTextures::BeginFrame(std::uint64_t frame, const Matrix4x4_SIMD& viewProjection)
    {
        // 直前のフレームで描いていれば、そのとき最初に書いた画像がそのまま残っている
        const bool continued = m_lastFrame != 0 && m_lastFrame + 1 == frame;
        for (auto& name : m_names)
        {
            name.previous = continued ? name.first : NO_IMAGE;
            name.first = NO_IMAGE;
            name.current = NO_IMAGE;
        }
        m_lastFrame = frame;
        m_previousViewProjection = continued ? m_viewProjection : viewProjection;
        m_viewProjection = viewProjection;
    }

    ViewImage* ViewTextures::FindImage(TextureId id)
    {
        const auto previousOf = TextureCatalog::Get(id).previousOf;
        const auto index = previousOf == NO_TEXTURE ? m_names[id].current : m_names[previousOf].previous;
        return index == NO_IMAGE ? nullptr : &m_images[index];
    }

    ViewImage& ViewTextures::BeginRender(TextureId id)
    {
        const auto current = m_names[id].current;
        return current != NO_IMAGE ? m_images[current] : BeginWrite(id);
    }

    ViewImage& ViewTextures::BeginWrite(TextureId id)
    {
        // 今読んでいる画像と前フレームの画像を避け、次のフレームが読むなら、このフレームで最初に書いた画像も残す。
        // 枚数は RenderGraph が使い方から決めているので、必ず 1 枚は空いている
        auto& name = m_names[id];
        auto index = name.offset;
        while (index == name.current || index == name.previous || index == name.first)
            ++index;

        name.current = index;
        if (m_usages[id].keepsPrevious && name.first == NO_IMAGE)
            name.first = index;
        return m_images[index];
    }

    void ViewTextures::Transition(ID3D12GraphicsCommandList* commandList, TextureId id, D3D12_RESOURCE_STATES state)
    {
        auto* image = FindImage(id);
        if (!image || image->state == state)
            return;

        const auto barrier = CD3DX12_RESOURCE_BARRIER::Transition(image->resource.Get(), image->state, state);
        commandList->ResourceBarrier(1, &barrier);
        image->state = state;
    }

    std::array<std::uint32_t, 2> ViewTextures::GetSize(TextureId id) const
    {
        const auto& desc = TextureCatalog::Get(id);
        if (desc.fixedSize != 0)
            return { desc.fixedSize, desc.fixedSize };
        const auto divide = [&desc](LONG size) { return (static_cast<std::uint32_t>(size) + desc.divisor - 1) / desc.divisor; };
        return { divide(m_scissor.right), divide(m_scissor.bottom) };
    }
}
