/*=============================================================================

 File   : SkyRenderPass.h
 Desc   : Camera 背景用の Sky 描画を記録する。

------------------------------------------------------------------------------

 Date   : 2026/12/07
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _SKY_RENDER_PASS_H_
#define _SKY_RENDER_PASS_H_

#include "Graphics/Camera.h"
#include "Graphics/IRenderPass.h"

namespace Hestia
{
    /// @brief SkyTexture モードのビューへ全画面 Sky を記録する。
    class SkyRenderPass final : public IRenderPass
    {
    public:
        void Build(std::span<const RenderData>, std::span<const UIRenderItem>,
            const DX12Resources&) override {}
        void Sort() override {}
        void Record(std::span<const RenderData>, std::span<const UIRenderItem>,
            const RenderPassRecordContext& context) override;
        void ClearFrame() override {}

    private:
        AssetHandle<MaterialShader> m_shader;
        bool m_shaderLoadAttempted = false;
    };
}

#endif // _SKY_RENDER_PASS_H_
