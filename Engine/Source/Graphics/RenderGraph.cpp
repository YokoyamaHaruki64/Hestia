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
#include <string>
#include <utility>

namespace Hestia
{
    namespace
    {
        // 使い方に必要な、資源の状態と作成時の許可
        struct AccessInfo
        {
            D3D12_RESOURCE_STATES state;
            D3D12_RESOURCE_FLAGS flags;
        };

        // TextureAccess の順に並べる
        constexpr AccessInfo ACCESS_INFOS[] = {
            { D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE, D3D12_RESOURCE_FLAG_NONE },
            { D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET },
            { D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL },
            { D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS },
        };
    }

    TextureUsages RenderGraph::CollectUsages()
    {
        TextureUsages usages{};
        for (const auto& pass : m_passes)
        {
            for (const auto& [id, access, clear] : pass.pass->GetDesc().uses)
            {
                auto& usage = usages[id];
                if (access == TextureAccess::Read)
                {
                    // 前フレームの画像は、最初のフレームでは黒になるのが正常なので確かめない
                    const auto& desc = TextureCatalog::Get(id);
                    if (desc.previousOf != NO_TEXTURE)
                        usages[desc.previousOf].keepsPrevious = true;
                    else if (usage.imageCount == 0 && !desc.optional)
                        ReportUnwritten(*pass.pass, id);
                    continue;
                }

                // 書かれている名前へ CS で書くときは、今の画像を読めるよう別の画像へ書く
                if (usage.imageCount == 0 || access == TextureAccess::Write)
                    ++usage.imageCount;
                usage.flags |= ACCESS_INFOS[std::to_underlying(access)].flags;
            }
        }

        // 往復には 2 枚あれば足りる。前フレームを残す名前は、前の画像と最初に書いた画像も避けるので 4 枚まで要る
        for (auto& usage : usages)
        {
            if (usage.imageCount == 0)
                usage = {};
            else if (usage.keepsPrevious)
                usage.imageCount = std::min(usage.imageCount + 1, 4u);
            else
                usage.imageCount = std::min(usage.imageCount, 2u);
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
            // 読むものは書くものより前に並ぶので、同じ名前を読みながら書く Pass は古い画像を読める
            pass.textureIndices.fill(blackTexture);
            for (const auto& use : pass.pass->GetDesc().uses)
            {
                auto* image = use.access == TextureAccess::Read ? textures.FindImage(use.id)
                    : use.access == TextureAccess::Write ? &textures.BeginWrite(use.id) : &textures.BeginRender(use.id);
                if (!image)
                    continue;
                if (use.access == TextureAccess::Read)
                    pass.textureIndices[use.id] = image->srv;
                pass.textures.push_back({ use, image });

                // 状態が違えば遷移する。続けて UAV へ書くときは、前の書き込みを待つバリアを足す
                const auto state = ACCESS_INFOS[std::to_underlying(use.access)].state;
                if (image->state != state)
                    pass.barriers.push_back(CD3DX12_RESOURCE_BARRIER::Transition(image->resource.Get(),
                        std::exchange(image->state, state), state));
                else if (use.access == TextureAccess::Write)
                    pass.barriers.push_back(CD3DX12_RESOURCE_BARRIER::UAV(image->resource.Get()));
            }
        }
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
                commandList->ClearRenderTargetView(descriptors.GetRTVHandle(texture.image->rtv), VIEW_TEXTURE_CLEAR_COLOR,
                    0, nullptr);
                continue;
            }
            for (std::size_t slice = 0; slice < TextureCatalog::Get(texture.id).arraySize; ++slice)
                commandList->ClearDepthStencilView(descriptors.GetDSVHandle(texture.image->dsvs[slice]),
                    D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);
        }
    }
}
