/*=============================================================================

 File   : RenderPipeline.h
 Desc   : 描画の Pass の並びを決める型を宣言する。

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _RENDER_PIPELINE_H_
#define _RENDER_PIPELINE_H_

#include "Graphics/IRenderPass.h"
#include "Graphics/RenderGraph.h"

#include <memory>
#include <unordered_map>
#include <vector>

namespace Hestia
{
    class ComputePass;
    class ScreenEffect;

    /// @brief どの Pass をどの順で実行するかを決める
    /// @note GPU 資源の作成、値の転送、バリア、記録は行わない。それらは DX12Backend と RenderGraph が受け持つ
    class RenderPipeline
    {
    public:
        RenderPipeline();
        ~RenderPipeline();

        /// @brief エンジンの Pass を実行順に作る
        void Initialize();
        void Finalize();

        /// @brief .scrsh を中の Pass に展開して登録する
        void RegisterScreenEffect(const ScreenEffect& effect);

        /// @brief 全 Pass の準備をする。Frame Setup で 1 回呼ぶ
        void Prepare(const PassExecuteContext& context);

        /// @brief 1 ビュー分の Pass を、ON と OFF の区別を付けて実行順に足す
        /// @param settings graph を使い終わるまで借用する
        void AddPasses(RenderGraph& graph, const RenderView& view, const RenderSettings& settings);

    private:
        std::vector<std::unique_ptr<IRenderPass>> m_passes; // 並びがそのまま実行順になる
        std::size_t m_effectPosition = 0;               // m_passes の中で、.scrsh の Pass を差し込む位置
        std::unordered_map<const ScreenEffect*, std::vector<ComputePass>> m_effects; // キーは AssetSystem から借用
    };
}

#endif // _RENDER_PIPELINE_H_
