/*=============================================================================

 File   : ComputePass.h
 Desc   : 画面の大きさのCompute Shaderを実行する描画パス

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _COMPUTE_PASS_H_
#define _COMPUTE_PASS_H_

#include "Graphics/IRenderPass.h"

#include <vector>

namespace Hestia
{
    /// @brief 画面の大きさの CS を 1 回実行する。.scrsh の Pass が使う
    /// @note 宣言では、読むものの後に書くものを並べる。書き込み先の UAV の番号を宣言の順に b5 へ渡す
    class ComputePass final : public IRenderPass
    {
    public:
        static constexpr std::size_t MAX_OUTPUTS = 8;   // b5 で渡せる番号の数

        /// @param shader Bytecode。PSO を作ってから実行する。中身を Pass より長く動かさない
        ComputePass(RenderPassDesc desc, const std::vector<std::byte>& shader)
            : IRenderPass(std::move(desc)), m_shader(&shader)
        {
        }

        void Execute(const PassExecuteContext& context, std::uint32_t viewIndex, const GraphPass& node,
            PassOutput& output) override;

    private:
        const std::vector<std::byte>* m_shader;         // 非所有
    };
}

#endif // _COMPUTE_PASS_H_
