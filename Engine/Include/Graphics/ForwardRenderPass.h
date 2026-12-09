/*=============================================================================

 File   : ForwardRenderPass.h
 Desc   : Forward描画の展開、ソート、CommandList記録を管理する

------------------------------------------------------------------------------

 Date   : 2026/11/07
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _FORWARD_RENDER_PASS_H_
#define _FORWARD_RENDER_PASS_H_

#include "Graphics/IRenderPass.h"
#include <vector>

namespace Hestia
{
    /// @brief Forward の描画をソートし、不透明描画、Sky、透明描画の順に記録する
    class ForwardRenderPass final : public IRenderPass
    {
    public:
        /// @brief バッチ範囲を破棄し、次のフレームに容量を再利用する
        void ClearFrame() override;

        void Build(std::span<DrawCommand> commands, std::span<const RenderItem> items,
            std::span<const UIRenderItem> uiSubmissions) override;
        void Sort(std::span<DrawCommand> commands, std::span<const RenderItem> items) override;
        void Record(std::span<const DrawCommand> commands, std::span<const UIRenderItem> uiSubmissions,
            const RenderPassRecordContext& context) override;

    private:
        struct InstanceData
        {
            Matrix4x4_SIMD m_worldMatrix;
            Vector4 m_color;
        };
        static_assert(sizeof(InstanceData) == 80 && offsetof(InstanceData, m_color) == 64);

        void DrawMesh(DX12Frames& frames, const DX12Resources& resources, const DXMesh& mesh, const SubMesh& range,
            D3D_PRIMITIVE_TOPOLOGY topology, std::span<const VertexStream> streams, UINT instanceCount);
        void RecordBatches(std::span<const DrawCommand> commands, std::span<const DrawBatch> batches,
            const RenderPassRecordContext& context);

        std::vector<DrawBatch> m_batches;
        std::size_t m_firstTransparentBatch = 0;
        std::vector<InstanceData> m_instances; // バッチごとのUpload用作業領域
    };
}

#endif // _FORWARD_RENDER_PASS_H_
