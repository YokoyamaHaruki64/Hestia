/*=============================================================================

 File   : UIData.h
 Desc   : Canvas、UIのレイアウト、画像描画のComponentを定義する

------------------------------------------------------------------------------

 Date   : 2026/12/07
 Author : Yokoyama Haruki

===============================================================================*/

#ifndef _UI_DATA_H_
#define _UI_DATA_H_

#include <cmath>
#include <cstdint>

#include "API/AssetTypes.h"
#include "Engine/Include/API/SerializeFields.h"
#include "Utility/Include/Math/Matrix4x4_SIMD.h"

namespace Hestia
{
    /// @brief 左上から行優先に並べたAnchorとPivotの9点
    enum class UIAlignment : std::uint8_t
    {
        TopLeft, TopCenter, TopRight,
        MiddleLeft, Center, MiddleRight,
        BottomLeft, BottomCenter, BottomRight
    };

    /// @brief スクリーンスペースのルート矩形と実描画サイズから求めた投影
    struct Canvas
    {
        Vector2 referenceSize{ 1920.0f, 1080.0f };
        Vector2 canvasSize{};                       // 基準解像度を画面に収めたときの論理解像度
        float canvasScale = 0.0f;                   // 画面pixel / 論理単位。0は未計算
        Matrix4x4_SIMD projection = Matrix4x4_SIMD::Identity();    // 左上原点・Y下向きの論理座標からクリップ空間への投影

        static Vector2 GetReferenceSize(EntityHandle entity);
        static bool SetReferenceSize(EntityHandle entity, const Vector2& size);

        SERIALIZE_FIELDS(
            ("referenceSize", &Canvas::GetReferenceSize, &Canvas::SetReferenceSize)
        )
    };

    /// @brief Anchor基準の論理座標、矩形サイズ、回転と拡縮の設定
    struct UITransform
    {
        UIAlignment anchor = UIAlignment::TopLeft;
        UIAlignment pivot = UIAlignment::TopLeft;
        Vector2 position{};             // 親矩形上のAnchor点からのオフセット。論理座標
        Vector2 size{ 100.0f, 100.0f };
        float rotation = 0.0f;          // ラジアン
        Vector2 scale{ 1.0f, 1.0f };
        EntityHandle canvas;            // 再配置時に解決した所属Canvas。未接続なら空で描画しない
        bool dirty = true;              // TransformCacheの再計算待ち。立てるときはUIの子孫へも伝播する

        SERIALIZE_FIELDS(
            ("anchor", &UITransform::GetAlignment<&UITransform::anchor>,
                &UITransform::SetAlignment<&UITransform::anchor>)
            ("pivot", &UITransform::GetAlignment<&UITransform::pivot>,
                &UITransform::SetAlignment<&UITransform::pivot>)
            ("position", &UITransform::GetValue<Vector2, &UITransform::position>,
                &UITransform::SetValue<Vector2, &UITransform::position>)
            ("size", &UITransform::GetValue<Vector2, &UITransform::size>,
                &UITransform::SetValue<Vector2, &UITransform::size>)
            ("rotation", &UITransform::GetValue<float, &UITransform::rotation>,
                &UITransform::SetValue<float, &UITransform::rotation>)
            ("scale", &UITransform::GetValue<Vector2, &UITransform::scale>,
                &UITransform::SetValue<Vector2, &UITransform::scale>)
        )

        /// @brief Local 値を検証して書き込み、子孫の配置を無効化する
        template<class T, T UITransform::*Member>
        static bool SetValue(EntityHandle entity, const T& value)
        {
            auto* transform = Resolve(entity);
            if (transform == nullptr)
                return false;

            if constexpr (std::is_same_v<T, Vector2>)
            {
                if (!std::isfinite(value.x) || !std::isfinite(value.y))
                    return false;
            }
            else if (!std::isfinite(value))
                return false;

            // 子の配置と描画が同じ更新済み行列を読むよう枝全体を無効化
            transform->*Member = value;
            Invalidate(entity);
            return true;
        }

        /// @brief 9 点の Anchor または Pivot を整数で取得する
        template<UIAlignment UITransform::*Member>
        static std::int32_t GetAlignment(EntityHandle entity)
        {
            return static_cast<std::int32_t>(GetValue<UIAlignment, Member>(entity));
        }

        /// @brief 有効な Anchor または Pivot を設定し、子孫の配置を無効化する
        template<UIAlignment UITransform::*Member>
        static bool SetAlignment(EntityHandle entity, const std::int32_t& value)
        {
            auto* transform = Resolve(entity);
            if (transform == nullptr || value < 0 ||
                value > static_cast<std::int32_t>(UIAlignment::BottomRight))
                return false;

            // enumの範囲は外部入力を受け取るここで確認する
            transform->*Member = static_cast<UIAlignment>(value);
            Invalidate(entity);
            return true;
        }

    private:
        // 生存中EntityのUITransformを返す。破棄予約済み・不在はnullptr
        static UITransform* Resolve(EntityHandle entity);
        // 対象とUIの子孫を再配置対象にする
        static void Invalidate(EntityHandle entity);

        // 生存中ならメンバ値を、それ以外は既定値を返す
        template<class T, T UITransform::*Member>
        static T GetValue(EntityHandle entity)
        {
            const auto* transform = Resolve(entity);
            return transform != nullptr ? transform->*Member : T{};
        }
    };

    /// @brief 画像ごとのテクスチャ、Material、色、同じCanvas内の描画順
    struct UIImage
    {
        AssetHandle<Texture> mainImage;
        AssetHandle<Material> material;
        Color color{ 1.0f, 1.0f, 1.0f, 1.0f };         // リニア
        std::int32_t priority = 0;

        SERIALIZE_FIELDS(
            ("mainImage", &UIImage::GetMainImage, &UIImage::SetMainImage)
            ("material", &UIImage::GetMaterial, &UIImage::SetMaterial)
            ("color", &UIImage::color)
            ("priority", &UIImage::priority)
        )

        /// @brief 画像テクスチャを保存・編集用の GUID で取得する
        static AssetGuid GetMainImage(EntityHandle entity);
        /// @brief 画像テクスチャを GUID から解決する。空参照で解除する
        static bool SetMainImage(EntityHandle entity, const AssetGuid& ref);
        /// @brief 画像の Material を保存・編集用の GUID で取得する
        static AssetGuid GetMaterial(EntityHandle entity);
        /// @brief Material を GUID から解決する。空参照で標準 Material を使用する
        static bool SetMaterial(EntityHandle entity, const AssetGuid& ref);
    };
}

#endif // _UI_DATA_H_
