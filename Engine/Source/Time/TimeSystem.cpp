/*=============================================================================

 File   : TimeSystem.cpp
 Desc   : 時間値の更新と static 参照先の登録・解除を実装する。

------------------------------------------------------------------------------

 Date   : 2026/10/07
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Time/TimeSystem.h"

namespace Hestia
{
    TimeSystem* TimeSystem::s_instance = nullptr;

    void TimeSystem::Initialize()
    {
        assert(s_instance == nullptr);
        Reset();
        s_instance = this;
    }

    void TimeSystem::Reset() noexcept
    {
        m_data = TimeData{};
    }

    void TimeSystem::Finalize()
    {
        assert(s_instance == this);
        s_instance = nullptr;
    }

    void TimeSystem::SetTimeScale(float scale)
    {
        assert(s_instance != nullptr);
        if (!std::isfinite(scale) || scale < 0.0f)
            return;

        s_instance->m_data.timeScale = scale;
    }

    void TimeSystem::Update(float deltaTime)
    {
        assert(std::isfinite(deltaTime) && deltaTime >= 0.0f);

        m_data.unscaledDeltaTime = deltaTime;
        m_data.deltaTime = deltaTime * m_data.timeScale;

        m_data.unscaledTotalTime += m_data.unscaledDeltaTime;
        m_data.totalTime += m_data.deltaTime;
    }

    void TimeSystem::UpdateFixed(float fixedDeltaTime)
    {
        assert(std::isfinite(fixedDeltaTime) && fixedDeltaTime >= 0.0f);

        m_data.unscaledFixedDeltaTime = fixedDeltaTime;
        m_data.fixedDeltaTime = fixedDeltaTime * m_data.timeScale;
    }
}
