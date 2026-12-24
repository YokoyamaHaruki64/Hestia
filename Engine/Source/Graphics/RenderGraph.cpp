/*=============================================================================

 File   : RenderGraph.cpp
 Desc   : 読み書きの宣言からテクスチャの作成とバリアを決める処理を実装する。

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Graphics/RenderGraph.h"

#include "D3DX12/d3dx12.h"
#include "Graphics/DX12Descriptors.h"
#include "Log/Logger.h"

#include <algorithm>
#include <array>
#include <string>

namespace Hestia
{
    namespace
    {
        // 使い方に必要な資源の状態を返す
        D3D12_RESOURCE_STATES GetState(TextureAccess access)
        {
            switch (access)
            {
            case TextureAccess::RenderTarget: return D3D12_RESOURCE_STATE_RENDER_TARGET;
            case TextureAccess::DepthWrite:   return D3D12_RESOURCE_STATE_DEPTH_WRITE;
            case TextureAccess::Write:        return D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            default:
                return D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
            }
        }
    }

    TextureUsages RenderGraph::CollectUsages()
    {
        TextureUsages usages{};
        std::array<bool, MAX_VIEW_TEXTURES> written{};
        std::array<std::uint32_t, MAX_VIEW_TEXTURES> rewrites{};
        for (const auto& pass : m_passes)
        {
            for (const auto& [id, access, clear] : pass.pass->GetDesc().uses)
            {
                const auto& desc = TextureCatalog::Get(id);
                if (access == TextureAccess::Read)
                {
                    // 前フレームの画像は、最初のフレームでは黒になるのが正常なので確かめない
                    if (desc.previousOf != NO_TEXTURE)
                        usages[desc.previousOf].keepsPrevious = true;
                    else if (!written[id] && !desc.optional)
                        ReportUnwritten(*pass.pass, id);
                    continue;
                }

                // 書かれている名前へ CS で書くときは、今の画像を読めるよう別の画像へ書く
                if (access == TextureAccess::Write && written[id])
                    ++rewrites[id];
                written[id] = true;
                usages[id].renderTarget |= access == TextureAccess::RenderTarget;
                usages[id].depth |= access == TextureAccess::DepthWrite;
                usages[id].unordered |= access == TextureAccess::Write;
            }
        }

        // 往復には 2 枚あれば足りる。前フレームを残す名前は、前の画像と最初に書いた画像を避けるので 2 枚増える
        for (TextureId id = 0; id < MAX_VIEW_TEXTURES; ++id)
        {
            auto& usage = usages[id];
            if (!written[id])
                usage = {};
            else if (usage.keepsPrevious)
                usage.imageCount = 2 + std::min(rewrites[id], 2u);
            else
                usage.imageCount = 1 + std::min(rewrites[id], 1u);
        }
        return usages;
    }

    void RenderGraph::ReportUnwritten(const IRenderPass& pass, TextureId texture)
    {
        const std::pair key{ &pass, texture };
        if (std::ranges::contains(m_reported, key))
            return;
        m_reported.push_back(key);
        Logger::Error("Render pass '" + std::string(pass.GetDesc().name) + "' reads '" +
            TextureCatalog::Get(texture).name + "', but no pass before it writes that texture. It reads black instead");
    }

    void RenderGraph::Build(ViewTextures& textures, std::uint32_t blackTexture)
    {
        std::erase_if(m_passes, [](const GraphPass& pass) { return !pass.enabled; });
        for (auto& pass : m_passes)
        {
            // 同じ名前を読みながら書く Pass が古い画像を読めるよう、読む画像を先に決める
            pass.textureIndices.fill(blackTexture);
            for (const auto& [id, access, clear] : pass.pass->GetDesc().uses)
            {
                if (access != TextureAccess::Read)
                    continue;
                if (auto* image = textures.FindImage(id))
                {
                    pass.textureIndices[id] = image->srv;
                    AddTexture(pass, { id, access, clear, image }, *image);
                }
            }
            for (const auto& [id, access, clear] : pass.pass->GetDesc().uses)
            {
                if (access == TextureAccess::Read)
                    continue;
                auto& image = access == TextureAccess::Write ? textures.BeginWrite(id) : textures.BeginRender(id);
                AddTexture(pass, { id, access, clear, &image }, image);
            }
        }
    }

    void RenderGraph::AddTexture(GraphPass& pass, const PassTexture& texture, ViewImage& image)
    {
        // 状態が違えば遷移する。続けて UAV へ書くときは、前の書き込みを待つバリアを足す
        pass.textures.push_back(texture);
        const auto state = GetState(texture.access);
        if (image.state != state)
        {
            pass.barriers.push_back(CD3DX12_RESOURCE_BARRIER::Transition(image.resource.Get(), image.state, state));
            image.state = state;
        }
        else if (texture.access == TextureAccess::Write)
            pass.barriers.push_back(CD3DX12_RESOURCE_BARRIER::UAV(image.resource.Get()));
    }

    void RenderGraph::RecordBegin(ID3D12GraphicsCommandList* commandList, const DX12Descriptors& descriptors,
        const GraphPass& pass)
    {
        // 1 つの Pass の前のバリアは 1 回にまとめる
        if (!pass.barriers.empty())
            commandList->ResourceBarrier(static_cast<UINT>(pass.barriers.size()), pass.barriers.data());

        // クリアは描画先の設定なしで行える。影は可視物のないカスケードも含めて全スライスを消す
        for (const auto& texture : pass.textures)
        {
            if (!texture.clear)
                continue;
            if (texture.access == TextureAccess::RenderTarget)
            {
                commandList->ClearRenderTargetView(descriptors.GetRTVHandle(texture.image->rtv),
                    TextureCatalog::Get(texture.id).clearColor.data(), 0, nullptr);
                continue;
            }
            for (const auto dsv : texture.image->dsvs)
            {
                if (dsv >= 0)
                    commandList->ClearDepthStencilView(descriptors.GetDSVHandle(dsv), D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);
            }
        }
    }
}
