/*=============================================================================

 File   : UIRenderPass.h
 Desc   : Gameビューの矩形UIを記録する描画パス

------------------------------------------------------------------------------

 Date   : 2026/12/07
 Author : Yokoyama Haruki

===============================================================================*/

#ifndef _UI_RENDER_PASS_H_
#define _UI_RENDER_PASS_H_

#include "Graphics/IRenderPass.h"

namespace Hestia
{
    class UIRenderPass final : public IRenderPass
    {
    public:
        /// @brief 全UI画像で共用する単位矩形を生成
        bool Initialize(ID3D12Device* device);

        void Build(std::span<DrawCommand> commands, std::span<const RenderItem> items,
            std::span<const UIRenderItem> uiSubmissions) override;
        void Sort(std::span<DrawCommand> commands, std::span<const RenderItem> items) override;
        void Record(std::span<const DrawCommand> commands, std::span<const UIRenderItem> uiSubmissions,
            const RenderPassRecordContext& context) override;
        void ClearFrame() override;

    private:
        struct ImageDraw
        {
            std::size_t m_itemIndex;
            const Material* m_material;
            int m_priority;
        };

        ComPtr<ID3D12Resource> m_quad;
        std::array<D3D12_VERTEX_BUFFER_VIEW, static_cast<size_t>(VertexStream::Count)> m_vertexViews{};
        D3D12_INDEX_BUFFER_VIEW m_indexView{};
        AssetHandle<Material> m_defaultMaterial;
        std::vector<ImageDraw> m_draws;
    };
}

#endif // _UI_RENDER_PASS_H_
