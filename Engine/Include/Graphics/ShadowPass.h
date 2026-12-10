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
#include <vector>

namespace Hestia
{
    /// @brief 振り分け済みの ShadowCaster を現在のビューの深度配列へ描画する
    class ShadowPass final : public IRenderPass
    {
    public:
        /// @brief カメラの影範囲を光の進行方向から見た正射影に収める
        /// @param worldTexelSize 影テクスチャの1テクセルが覆うワールド空間の幅と高さのうち大きい方
        /// @return 投影を計算できた: true / カメラの範囲が無効: false
        static bool FitViewProjection(const CameraConstants& camera, const DirectionalLightData& light,
            float nearZ, float farZ, Matrix4x4_SIMD& viewProjection, float& worldTexelSize);

        void Build(std::span<DrawCommand>, std::span<const RenderItem>, std::span<const RenderObjectData>) override {}
        void Sort(std::span<DrawCommand> commands, std::span<const RenderItem> items) override;
        void Record(std::span<const DrawCommand> commands, const RenderPassRecordContext& context) override;

    private:
        std::vector<DrawBatch> m_batches;
        std::vector<InstanceConstants> m_instances;
    };
}

#endif // _SHADOW_PASS_H_
