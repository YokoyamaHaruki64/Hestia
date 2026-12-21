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
    /// @brief カメラから見える物体を集めてソートし、不透明描画、背景、透明描画の順に記録する
    class ForwardRenderPass final : public IRenderPass
    {
    public:
        /// @brief ビューごとの作業データをビュー数に合わせる。Frame Setup で呼ぶ
        void PrepareViews(std::size_t viewCount) { m_views.resize(viewCount); }

        /// @brief Build（カリング・コマンドの構築・キー）→ Sort（並べ替え・バッチ化）→ Record の順に処理する
        /// @note Build と Record は件数が多ければ範囲に分けて並列に処理する。Sort は直列
        void Execute(const PassExecuteContext& context, std::uint32_t viewIndex, PassOutput& output) override;

    private:
        // ビューごとの作業データ。同じパスの別ビューと共有しない
        struct PerView
        {
            VisibleSet visible;
            std::vector<VisibleSet> parts;              // 範囲カリングの範囲ごとの収集先
            std::vector<DrawCommand> sortScratch;       // 基数ソートの振り分け先。visible.commands と交互に使う
            std::vector<DrawBatch> batches;             // Sort で確定し、同じビューの Record まで保持する
            std::size_t firstTransparentBatch = 0;      // 背景の後に描く最初のバッチ。これより前は RenderQueue 2500 以下
        };

        // [first, last) のコマンドに並べ替えキーを書く。透明側は同じ Queue 内の提出順を保つ
        static void Build(std::span<DrawCommand> commands, std::span<const RenderItem> items,
            std::size_t first, std::size_t last);
        // キーで並べ替えてバッチにまとめる
        static void Sort(PerView& work);
        // ビューの背景 Material を、不透明物と透明物の間に描くリストを足す
        // @return 背景を記録した: true
        static bool RecordBackground(const PassExecuteContext& context, const RenderView& view, PassOutput& output);

        std::vector<PerView> m_views;                   // ビューの添字で引く。容量はフレームをまたいで残す
    };
}

#endif // _FORWARD_RENDER_PASS_H_
