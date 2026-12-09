/*=============================================================================

 File   : ShadowPass.h
 Desc   : ビューごとの Shadow Map を記録する Pass を定義する

------------------------------------------------------------------------------

 Date   : 2026/12/09
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _SHADOW_PASS_H_
#define _SHADOW_PASS_H_

#include "Graphics/IRenderPass.h"

namespace Hestia
{
    /// @brief 振り分け済みの ShadowCaster を現在のビューの深度配列へ描画する
    class ShadowPass final : public IRenderPass
    {
    public:
        /// @brief カメラの影範囲を光の進行方向から見た正射影に収める
        /// @return 投影を計算できた: true / カメラの範囲が無効: false
        static bool FitViewProjection(const CameraConstants& camera, const DirectionalLightData& light,
            Matrix4x4_SIMD& viewProjection);

        void Build(std::span<DrawCommand>, std::span<const RenderItem>, std::span<const RenderObjectData>) override {}
        void Sort(std::span<DrawCommand>, std::span<const RenderItem>) override {}
        void Record(std::span<const DrawCommand> commands, const RenderPassRecordContext& context) override;
    };
}

#endif // _SHADOW_PASS_H_
