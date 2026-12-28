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
    class UIRenderPass final : public IRenderPass
    {
    public:
        UIRenderPass();

        bool IsUsed(const RenderView& view) const override { return view.renderUI; }

        /// @brief 提出された UI の描画資源を解決して並べる。同じ優先度は提出順、SubMesh 順、Pass 順を保つ
        /// @pre context.uiItems と GPU 資源は全ビューの Execute 終了まで有効
        void Prepare(const PassExecuteContext& context) override;

        /// @brief ビューの描画先に準備済みの UI を 1 本のリストで重ねる
        /// @note 件数が少ないため分割しない。Prepare の結果は全ビューで読むだけにする
        void Execute(const PassExecuteContext& context, std::uint32_t viewIndex, const GraphPass& node,
            PassOutput& output) override;

    private:
        // 準備済みの UI を Priority 順に記録し、描画件数を返す
        RenderCounters Record(DX12CommandRecorder& recorder, const PassExecuteContext& context) const;

        // SubMesh と Shader Pass の組ごとに展開した 1 Draw 分の解決結果
        struct PreparedDraw
        {
            const UIDrawItem* ui;                       // フレームの提出列を全ビューの Record まで借用する
            const DXMesh* mesh;
            const DXMaterial* material;
            const MaterialShaderPass* pass;
            std::size_t subMeshIndex;
            uint32_t mainImageIndex;                    // MainImage の SRV。未設定時は白 Texture
        };

        std::vector<PreparedDraw> m_draws;              // Priority 順に安定ソート済み
    };
}

#endif // _UI_RENDER_PASS_H_
