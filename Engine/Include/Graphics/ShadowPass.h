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
    class ShadowPass final
    {
    public:
        /// @brief カメラの影範囲を光の進行方向から見た正射影に収める
        /// @param worldTexelSize 影テクスチャの1テクセルが覆うワールド空間の幅と高さのうち大きい方
        /// @return 投影を計算できた: true / カメラの範囲が無効: false
        static bool FitViewProjection(const CameraConstants& camera, const DirectionalLightData& light,
            float nearZ, float farZ, Matrix4x4_SIMD& viewProjection, float& worldTexelSize);

        /// @brief ビューの影範囲をカスケードに分け、光源の値と各カスケードの行列を持つ照明定数を作る
        /// @return 照明定数。光が弱い・影の距離が 0 以下・投影を計算できない場合は cascadeCount = 0（影なし）
        static LightConstants BuildLightConstants(const CameraConstants& camera, const DirectionalLightData& light);

        /// @brief 深度配列を描画可能にする。false ならこのビューの影をスキップする
        bool BeginView(const RenderPassRecordContext& context);
        /// @brief このカスケード内の可視コマンドをバッチ化する
        void Sort(std::span<DrawCommand> commands, std::span<const RenderItem> items);
        /// @brief 可視コマンドがない場合も対象スライスの深度をクリアする
        void RecordCascade(std::size_t cascade, std::span<const DrawCommand> commands,
            const RenderPassRecordContext& context);
        /// @brief 深度配列を Forward から参照可能に戻す
        void EndView(const RenderPassRecordContext& context);

    private:
        std::vector<DrawBatch> m_batches;               // カスケードごとに Sort で作り直す
    };
}

#endif // _SHADOW_PASS_H_
