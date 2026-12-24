/*=============================================================================

 File   : TextureCatalog.cpp
 Desc   : 画面用のテクスチャの名前と形式の一覧を実装する。

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Graphics/TextureCatalog.h"

#include "Graphics/DX12Support.h"

#include <array>

namespace Hestia
{
    namespace
    {
        std::array<ViewTextureDesc, ViewTextureId::Count> MakeDescs()
        {
            using namespace ViewTextureId;
            constexpr auto NONE = DXGI_FORMAT_UNKNOWN;
            std::array<ViewTextureDesc, Count> descs;
            constexpr auto COLOR = DXGI_FORMAT_R8G8B8A8_UNORM;

            // FinalColor のクリア値は、Camera の背景に Material を使わないときに見える
            descs[FinalColor] = { .name = "FinalColor", .format = COLOR, .srv = COLOR, .uav = COLOR, .rtv = COLOR,
                .clearColor = { 0.1f, 0.4f, 0.5f, 1.0f } };
            descs[SceneDepth] = { .name = "SceneDepth", .format = DXGI_FORMAT_R24G8_TYPELESS,
                .srv = DXGI_FORMAT_R24_UNORM_X8_TYPELESS, .uav = NONE, .rtv = NONE, .dsv = DXGI_FORMAT_D24_UNORM_S8_UINT };
            descs[ShadowMap] = { .name = "ShadowMap", .format = DXGI_FORMAT_R32_TYPELESS, .srv = DX12_SHADOW_SRV_FORMAT,
                .uav = NONE, .rtv = NONE, .dsv = DX12_SHADOW_DEPTH_FORMAT, .fixedSize = DX12_SHADOW_MAP_SIZE,
                .arraySize = 4, .optional = true };
            return descs;
        }
    }

    const ViewTextureDesc& TextureCatalog::Get(TextureId id)
    {
        static const auto s_descs = MakeDescs();
        return s_descs[id];
    }
}
