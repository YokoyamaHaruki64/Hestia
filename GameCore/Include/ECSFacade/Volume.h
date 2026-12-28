/*=============================================================================

 File   : Volume.h
 Desc   : ScriptからVolumeを操作する値型Facade

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _GAME_CORE_VOLUME_H_
#define _GAME_CORE_VOLUME_H_

#include "Engine/Include/API/ECSProcess/VolumeAPI.h"

namespace HestiaGame
{
    class World;

    /// @brief Entity の Volume を操作する値型 Facade。効果は .scrsh の名前で指す
    /// @note API を借用するため、取得した GameRuntime の寿命内で使用する。
    /// 効果の追加と並べ替えは Editor で行い、演出で使う効果は OFF で入れておく
    class Volume
    {
    public:
        using API = Hestia::VolumeAPI;

        /// @brief 未接続の Facade を作る。
        Volume() = default;

        /// @brief 生存中かつ Volume を持つ Entity を参照していれば true。
        bool IsValid() const noexcept { return m_api && m_api->IsValid(m_entity); }

        /// @brief 値が一番大きい Volume だけが使われる
        bool SetPriority(std::int32_t priority) noexcept { return m_api && m_api->SetPriority(m_entity, priority); }
        bool SetAmbient(const HDRColor& color) noexcept { return m_api && m_api->SetAmbient(m_entity, color); }
        /// @brief ToneMap の露出を段数で設定する
        bool SetExposure(float exposure) { return SetFloat("ToneMap", "_Exposure", exposure); }

        /// @brief 一覧に入っている効果の ON/OFF を切り替える
        bool SetEffectEnabled(std::string_view effect, bool enabled) noexcept
        {
            return m_api && m_api->SetEffectEnabled(m_entity, effect, enabled);
        }

        bool SetBool(std::string_view effect, std::string_view name, const bool& value) { return SetProperty(effect, name, value); }
        bool SetInt(std::string_view effect, std::string_view name, const int32_t& value) { return SetProperty(effect, name, value); }
        bool SetFloat(std::string_view effect, std::string_view name, const float& value) { return SetProperty(effect, name, value); }
        bool SetFloat2(std::string_view effect, std::string_view name, const Vector2& value) { return SetProperty(effect, name, value); }
        bool SetFloat3(std::string_view effect, std::string_view name, const Vector3& value) { return SetProperty(effect, name, value); }
        bool SetFloat4(std::string_view effect, std::string_view name, const Vector4& value) { return SetProperty(effect, name, value); }
        bool SetColor(std::string_view effect, std::string_view name, const Color& value) { return SetProperty(effect, name, value); }
        bool SetHDRColor(std::string_view effect, std::string_view name, const HDRColor& value) { return SetProperty(effect, name, value); }

        /// @brief 今の値を返す。効果か名前がなければ 0
        float GetFloat(std::string_view effect, std::string_view name) const
        {
            Hestia::MaterialPropertyValue value;
            const bool found = m_api && m_api->GetEffectProperty(m_entity, effect, name, value);
            const auto* item = found ? std::get_if<float>(&value) : nullptr;
            return item ? *item : 0.0f;
        }

    private:
        friend class World;

        bool SetProperty(std::string_view effect, std::string_view name, const Hestia::MaterialPropertyValue& value)
        {
            return m_api && m_api->SetEffectProperty(m_entity, effect, name, value);
        }

        // World::GetProcess が対象 Entity と接続中の API から生成する
        Volume(Hestia::EntityHandle entity, const API* api) noexcept : m_entity(entity), m_api(api) {}

        Hestia::EntityHandle m_entity;
        const API* m_api = nullptr;     // Engine が所有する Process API の借用。未接続なら null
    };
}

#endif // _GAME_CORE_VOLUME_H_
