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
    /// @brief フレームで一度だけ解決した矩形を UI 有効ビューで共有する
    class UIRenderPass final
    {
    public:
        /// @brief 同じ優先度は提出順、SubMesh 順、Pass 順を保つ
        /// @pre items と GPU 資源は全ビューの Record 終了まで有効
        void Prepare(std::span<const UIDrawItem> items, const DX12Resources& resources, const Material* missingMaterial);

        /// @brief 現在の描画先に準備済みの UI を重ねる
        void Record(const RenderPassRecordContext& context) const;

    private:
        struct PreparedDraw
        {
            const UIDrawItem* m_ui;
            const DXMesh* m_mesh;
            const DXMaterial* m_material;
            const MaterialShaderPass* m_pass;
            std::size_t m_subMeshIndex;
            uint32_t m_mainImageIndex;
        };

        std::vector<PreparedDraw> m_draws;
    };
}

#endif // _UI_RENDER_PASS_H_
