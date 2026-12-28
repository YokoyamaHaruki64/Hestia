/*=============================================================================

 File   : LightingPass.h
 Desc   : GBuffer から光を計算する Pass を宣言する。

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _LIGHTING_PASS_H_
#define _LIGHTING_PASS_H_

#include "Graphics/IRenderPass.h"

namespace Hestia
{
    /// @brief GBuffer から光を計算し、全画素の SceneColor を決める
    class LightingPass final : public IRenderPass
    {
    public:
        LightingPass();

        /// @brief ShadingModel ごとに画面全体へ 1 回ずつ実行する。担当しない画素はすぐ終わる
        /// @note Dispatch どうしは違う画素へ書くため、間にバリアは入れない
        void Execute(const PassExecuteContext& context, std::uint32_t viewIndex, const GraphPass& node,
            PassOutput& output) override;
    };
}

#endif // _LIGHTING_PASS_H_
