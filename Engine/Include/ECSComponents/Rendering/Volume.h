/*=============================================================================

 File   : Volume.h
 Desc   : 間接光とポストプロセスの設定をまとめたComponent

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _VOLUME_H_
#define _VOLUME_H_

#include <cstdint>
#include <vector>

#include "Engine/Include/API/SerializeFields.h"
#include "Engine/Include/Asset/PropertyValues.h"

namespace Hestia
{
    class ScreenEffect;

    /// @brief 一覧に入れた画面効果 1 つ分の設定
    struct VolumeEffect
    {
        const ScreenEffect* effect = nullptr;           // AssetSystem から借用
        bool enabled = true;
        PropertyValues properties;

        bool operator==(const VolumeEffect&) const = default;
    };

    /// @brief 間接光とポストプロセスの設定。有効なものの中で priority が一番大きい 1 つだけを使う
    /// @note Effect と Texture は AssetSystem の寿命内で使用する
    struct Volume
    {
        std::int32_t priority = 0;
        HDRColor ambient{ { 0.08f, 0.08f, 0.08f, 1.0f }, 0.0f };
        std::vector<VolumeEffect> hdr;                  // SSR や Bloom など。ToneMap の前に、並びの順でかける
        PropertyValues toneMap;
        std::vector<VolumeEffect> sdr;                  // ToneMap の後に、並びの順でかける

        SERIALIZE_FIELDS(
            ("priority", &Volume::priority)
            ("ambient", &Volume::ambient)
            ("hdr", &Volume::GetHDR, &Volume::SetHDR)
            ("toneMap", &Volume::GetToneMap, &Volume::SetToneMap)
            ("sdr", &Volume::GetSDR, &Volume::SetSDR)
        )

        // 以下は保存用。効果は GUID、値は名前と値の組で表す。解決できない効果と値は、ログを出してそれだけを外す
        static SerializedValue GetHDR(EntityHandle entity);
        static bool SetHDR(EntityHandle entity, const SerializedValue& value);
        static SerializedValue GetToneMap(EntityHandle entity);
        static bool SetToneMap(EntityHandle entity, const SerializedValue& value);
        static SerializedValue GetSDR(EntityHandle entity);
        static bool SetSDR(EntityHandle entity, const SerializedValue& value);
    };
}

#endif // _VOLUME_H_
