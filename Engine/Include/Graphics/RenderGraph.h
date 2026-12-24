/*=============================================================================

 File   : RenderGraph.h
 Desc   : 描画 Pass の並びと、読み書きの宣言を持つ型を宣言する。

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _RENDER_GRAPH_H_
#define _RENDER_GRAPH_H_

#include "Graphics/IRenderPass.h"

#include <span>
#include <utility>
#include <vector>

namespace Hestia
{
    /// @brief 1 ビュー分の Pass を並び順のまま持ち、宣言から書き込み先とバリアを決める
    /// @note Add した順がそのまま実行順になる。並べ替えは行わない
    class RenderGraph
    {
    public:
        void Clear() { m_passes.clear(); }

        /// @param pass Build の結果を使い終わるまで借用する
        void Add(IRenderPass& pass, bool enabled = true, const PackedProperties* properties = nullptr)
        {
            m_passes.push_back({ .pass = &pass, .enabled = enabled, .properties = properties });
        }

        /// @brief 並んだ Pass が使う名前と、名前ごとに要る画像の枚数を数える
        /// @note ON にした瞬間に作り直さなくて済むよう、OFF の Pass も数える。
        /// 前に書く Pass が並んでいない名前を読む Pass は、最初の 1 回だけログにエラーを出す
        TextureUsages CollectUsages();

        /// @brief OFF の Pass を除き、残りの Pass の画像とバリアを決めて、画像の状態の追跡を進める
        /// @param textures CollectUsages の結果で作った実体。BeginFrame を呼んだ直後のもの
        /// @param blackTexture 書かれていない名前を読むときに代わりに使う、黒い画像の SRV の番号
        void Build(ViewTextures& textures, std::uint32_t blackTexture);

        /// @brief Pass の前のバリアとクリアを記録する
        static void RecordBegin(ID3D12GraphicsCommandList* commandList, const DX12Descriptors& descriptors,
            const GraphPass& pass);

        std::span<GraphPass> GetPasses() { return m_passes; }

    private:
        // 書く Pass のない名前を読んでいることを、Pass と名前の組ごとに 1 回だけログに出す
        void ReportUnwritten(const IRenderPass& pass, TextureId texture);
        // 使う画像を足し、要るバリアを決めて画像の状態を進める
        static void AddTexture(GraphPass& pass, const PassTexture& texture, ViewImage& image);

        std::vector<GraphPass> m_passes;
        std::vector<std::pair<const IRenderPass*, TextureId>> m_reported;   // エラーを出し終えた組。毎フレーム出さないため
    };
}

#endif // _RENDER_GRAPH_H_
