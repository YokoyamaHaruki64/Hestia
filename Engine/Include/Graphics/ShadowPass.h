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
#include <array>
#include <vector>

namespace Hestia
{
    /// @brief カスケードごとに光源の視錐台で ShadowCaster を集め、ビューの深度配列へ描画する
    class ShadowPass final : public IRenderPass
    {
    public:
        ShadowPass();

        /// @brief カメラの影範囲を光の進行方向から見た正射影に収める
        /// @param worldTexelSize 影テクスチャの1テクセルが覆うワールド空間の幅と高さのうち大きい方
        /// @return 投影を計算できた: true / カメラの範囲が無効: false
        static bool FitViewProjection(const CameraConstants& camera, const DirectionalLightData& light,
            float nearZ, float farZ, Matrix4x4_SIMD& viewProjection, float& worldTexelSize);

        /// @brief ビューの影範囲をカスケードに分け、光源の値と各カスケードの行列を持つ照明定数を作る
        /// @return 照明定数。光が弱い・影の距離が 0 以下・投影を計算できない場合は cascadeCount = 0（影なし）
        static LightConstants BuildLightConstants(const CameraConstants& camera, const DirectionalLightData& light);

        void Prepare(const PassExecuteContext& context) override { m_views.resize(context.views.size()); }

        /// @brief カスケードを並列に収集・バッチ化・記録し、カスケードの順にリストを出力する
        /// @note カメラの外から落ちる影も拾えるよう、カメラではなく光源の視錐台で収集する。
        /// ShadowMap の遷移と各スライスのクリアは RenderGraph が先に記録する
        void Execute(const PassExecuteContext& context, std::uint32_t viewIndex, const GraphPass& node,
            PassOutput& output) override;

    private:
        static constexpr std::size_t MAX_CASCADES = 4;

        // カスケードごとの作業データ。カスケードは並列に処理するため、互いに共有しない
        struct PerCascade
        {
            VisibleSet visible;
            std::vector<VisibleSet> parts;              // 範囲カリングの範囲ごとの収集先
            std::vector<DrawCommand> sortScratch;       // 基数ソートの振り分け先
            std::vector<DrawBatch> batches;             // Sort で確定し、同じカスケードの Record まで保持する
            PassOutput output;                          // このカスケードのリストと時間。Execute がカスケードの順に集める
            RenderCounters render;
            CullingCounters culling;
        };

        // ビューごとの作業データ
        struct PerView
        {
            std::array<PerCascade, MAX_CASCADES> cascades;
        };

        // 1 カスケード分を収集・バッチ化・記録する
        static void ExecuteCascade(const PassExecuteContext& context, const RenderView& view, std::size_t cascade,
            std::uint16_t gpuParent, PerCascade& work);

        std::vector<PerView> m_views;                   // ビューの添字で引く。容量はフレームをまたいで残す
    };
}

#endif // _SHADOW_PASS_H_
